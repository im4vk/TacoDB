#include "execution/CartesianProductState.h"

#include <cstring>

#include "base/tdb_base.h"

namespace taco
{

    CartesianProductState::CartesianProductState(const CartesianProduct *plan,
                                                 std::unique_ptr<PlanExecState> &&left,
                                                 std::unique_ptr<PlanExecState> &&right)
        : PlanExecState(TAG(CartesianProductState), std::move(left), std::move(right)), m_plan(plan), m_outer_block_idx(0), m_global_outer_idx(0), m_at_end(false), m_has_current_tuple(false), m_inner_has_tuple(false)
    {
    }

    CartesianProductState::~CartesianProductState()
    {
    }

    void
    CartesianProductState::init()
    {
        // Initialize child states
        get_child(0)->init(); // outer (left)
        get_child(1)->init(); // inner (right)

        m_initialized = true;
        m_at_end = false;
        m_outer_block_idx = 0;
        m_global_outer_idx = 0;
        m_outer_block.clear();
        m_outer_block_storage.clear();
        m_current_record.clear();
        m_has_current_tuple = false;
        m_inner_has_tuple = false;
        m_outer_block_varlen_used = 0;

        // Cache pass-by-ref flags for the outer schema to avoid recomputing each block load
        m_outer_pass_by_ref.clear();
        if (const Schema *outer_schema = m_plan->get_child(0)->get_output_schema())
        {
            FieldId field_count = outer_schema->GetNumFields();
            m_outer_pass_by_ref.reserve(field_count);
            for (FieldId i = 0; i < field_count; ++i)
            {
                m_outer_pass_by_ref.push_back(outer_schema->FieldPassByRef(i));
            }
        }

        // Load first block of outer tuples (up to 2 pages worth)
        load_next_outer_block();

        // If outer is empty, we're done
        if (m_outer_block.empty())
        {
            m_at_end = true;
            return;
        }

        // Get first inner tuple for BNL
        // In BNL, we iterate: for each inner tuple, match with all outer tuples in block
        m_inner_has_tuple = get_child(1)->next_tuple();
        if (!m_inner_has_tuple)
        {
            // Inner is empty, so result is empty
            m_at_end = true;
        }
    }

    void
    CartesianProductState::load_next_outer_block()
    {
        m_outer_block.clear();
        m_outer_block_storage.clear();
        m_outer_block_idx = 0;
        m_outer_block_varlen_used = 0;

        // Target two pages of outer tuples in the block (plus one tuple slack)
        const size_t target_size = 2 * PAGE_SIZE;
        size_t block_payload_bytes = 0;

        // Ensure we have a backing buffer for varlen fields
        if (!m_outer_block_varlen_buffer || m_outer_block_varlen_capacity < target_size)
        {
            m_outer_block_varlen_buffer = unique_aligned_alloc(8, target_size);
            m_outer_block_varlen_capacity = target_size;
        }
        char *varlen_base = static_cast<char *>(m_outer_block_varlen_buffer.get());

        PlanExecState *outer = get_child(0);
        while (true)
        {
            Datum saved_pos = outer->save_position();
            if (!outer->next_tuple())
            {
                break;
            }

            auto record = outer->get_record();

            size_t tuple_varlen_bytes = 0;
            size_t tuple_payload_bytes = 0;
            std::vector<size_t> field_varlen_aligned;
            field_varlen_aligned.reserve(record.size());

            for (size_t i = 0; i < record.size(); ++i)
            {
                bool is_byref = (i < m_outer_pass_by_ref.size()) ? m_outer_pass_by_ref[i] : false;
                if (is_byref && !record[i].isnull())
                {
                    uint32_t len = record[i].GetVarlenSize();
                    size_t aligned_len = MAXALIGN(len);
                    tuple_varlen_bytes += aligned_len;
                    tuple_payload_bytes += aligned_len;
                    field_varlen_aligned.push_back(aligned_len);
                }
                else
                {
                    // Pass-by-value or null values occupy a scalar datum slot
                    tuple_payload_bytes += sizeof(datum_impl::DatumRep);
                    field_varlen_aligned.push_back(0);
                }
            }

            // Stop if adding this tuple would exceed the target block size (allow at least one tuple)
            if (!m_outer_block.empty() && (block_payload_bytes + tuple_payload_bytes > target_size))
            {
                if (!outer->rewind(saved_pos))
                {
                    LOG(kError, "CartesianProductState::load_next_outer_block: failed to rewind outer child");
                }
                break;
            }

            // Ensure varlen buffer has enough capacity; if block already has tuples, fall back to next block
            if (tuple_varlen_bytes > 0)
            {
                if (tuple_varlen_bytes > m_outer_block_varlen_capacity)
                {
                    // Only safe to grow when the block is empty to avoid invalidating stored pointers
                    if (!m_outer_block.empty())
                    {
                        if (!outer->rewind(saved_pos))
                        {
                            LOG(kError, "CartesianProductState::load_next_outer_block: failed to rewind outer child after capacity check");
                        }
                        break;
                    }

                    size_t new_capacity = m_outer_block_varlen_capacity;
                    if (new_capacity == 0)
                    {
                        new_capacity = target_size;
                    }
                    while (new_capacity < tuple_varlen_bytes)
                    {
                        new_capacity *= 2;
                    }
                    m_outer_block_varlen_buffer = unique_aligned_alloc(8, new_capacity);
                    m_outer_block_varlen_capacity = new_capacity;
                    varlen_base = static_cast<char *>(m_outer_block_varlen_buffer.get());
                    m_outer_block_varlen_used = 0;
                }

                if (tuple_varlen_bytes > (m_outer_block_varlen_capacity - m_outer_block_varlen_used))
                {
                    if (!outer->rewind(saved_pos))
                    {
                        LOG(kError, "CartesianProductState::load_next_outer_block: failed to rewind outer child when buffer full");
                    }
                    break;
                }
            }

            m_outer_block_storage.emplace_back();
            auto &stored_tuple = m_outer_block_storage.back();
            stored_tuple.reserve(record.size());

            std::vector<NullableDatumRef> refs;
            refs.reserve(record.size());

            for (size_t i = 0; i < record.size(); ++i)
            {
                bool is_byref = (i < m_outer_pass_by_ref.size()) ? m_outer_pass_by_ref[i] : false;
                if (record[i].isnull())
                {
                    stored_tuple.emplace_back(Datum::FromNull());
                }
                else if (is_byref)
                {
                    uint32_t len = record[i].GetVarlenSize();
                    size_t aligned_len = field_varlen_aligned[i];
                    size_t offset = m_outer_block_varlen_used;
                    std::memcpy(varlen_base + offset, record[i].GetVarlenBytes(), len);
                    stored_tuple.emplace_back(Datum::FromVarlenBytes(varlen_base + offset, len));
                    m_outer_block_varlen_used += aligned_len;
                }
                else
                {
                    stored_tuple.emplace_back(record[i].DeepCopy(false));
                }
            }

            for (const Datum &d : stored_tuple)
            {
                refs.emplace_back(d);
            }

            m_outer_block.emplace_back(std::move(refs));
            block_payload_bytes += tuple_payload_bytes;
        }

        // Note: We do NOT rewind inner here in proper BNL.
        // Inner is only rewound when we load a NEW block and need to start scanning inner again.
    }

    bool
    CartesianProductState::next_tuple()
    {
        if (!m_initialized || m_at_end)
        {
            m_has_current_tuple = false;
            return false;
        }

        // BNL iteration order: for each inner tuple, match with all outer tuples in block
        // This minimizes inner scans to once per block instead of once per tuple
        //
        // After init(): m_outer_block_idx = 0, m_inner_has_tuple = true (if non-empty)
        // First next_tuple() should return (outer[0], inner[0])
        // Then (outer[1], inner[0]), ..., (outer[n-1], inner[0])
        // Then (outer[0], inner[1]), ...
        
        // Check if this is the first call (we have valid state from init)
        if (m_inner_has_tuple && m_outer_block_idx < m_outer_block.size() && !m_has_current_tuple)
        {
            // First tuple: (outer[0], inner[0])
            m_has_current_tuple = true;
            return true;
        }
        
        while (true)
        {
            // Try to advance to next outer tuple in block (for current inner)
            m_outer_block_idx++;
            m_global_outer_idx++;
            
            if (m_outer_block_idx < m_outer_block.size())
            {
                // We have another outer tuple to pair with current inner
                m_has_current_tuple = true;
                return true;
            }
            
            // Exhausted all outer tuples in block for current inner
            // Move to next inner tuple
            m_inner_has_tuple = get_child(1)->next_tuple();
            
            if (m_inner_has_tuple)
            {
                // New inner tuple - restart from first outer in block
                // Reset global_outer_idx to start of this block
                m_global_outer_idx = m_global_outer_idx - m_outer_block.size();
                m_outer_block_idx = 0;
                m_has_current_tuple = true;
                return true;
            }
            
            // Inner exhausted for this block - load next outer block
            // m_global_outer_idx is already at the end of current block (one past last)
            
            load_next_outer_block();
            
            if (m_outer_block.empty())
            {
                // No more outer tuples
                m_at_end = true;
                m_has_current_tuple = false;
                return false;
            }
            
            // Rewind inner for the new block (this is the key BNL optimization!)
            get_child(1)->rewind();
            m_inner_has_tuple = get_child(1)->next_tuple();
            
            if (!m_inner_has_tuple)
            {
                // Inner is empty, so we're done
                m_at_end = true;
                m_has_current_tuple = false;
                return false;
            }
            
            // Start with first outer tuple in new block
            m_outer_block_idx = 0;
            m_has_current_tuple = true;
            return true;
        }
    }

    void
    CartesianProductState::node_properties_to_string(std::string &buf, int indent) const
    {
        // For debugging purpose, you can implement it base on your need.
    }

    std::vector<NullableDatumRef>
    CartesianProductState::get_record()
    {
        // Concatenate current outer and inner records
        std::vector<NullableDatumRef> result;

        // Get current outer tuple from the block
        const auto &outer_record = m_outer_block[m_outer_block_idx];

        // Get current inner tuple
        auto inner_record = get_child(1)->get_record();

        // Concatenate: outer fields followed by inner fields
        result.reserve(outer_record.size() + inner_record.size());
        result.insert(result.end(), outer_record.begin(), outer_record.end());
        result.insert(result.end(), inner_record.begin(), inner_record.end());

        return result;
    }

    void
    CartesianProductState::close()
    {
        if (m_initialized)
        {
            get_child(0)->close();
            get_child(1)->close();
            m_outer_block.clear();
            m_outer_block_storage.clear();
            m_current_record.clear();
            m_outer_block_varlen_used = 0;
            m_initialized = false;
        }
    }

    void
    CartesianProductState::rewind()
    {
        // Restart from the beginning
        get_child(0)->rewind();
        get_child(1)->rewind();

        m_at_end = false;
        m_outer_block_idx = 0;
        m_global_outer_idx = 0;
        m_outer_block.clear();
        m_outer_block_storage.clear();
        m_current_record.clear();
        m_outer_block_varlen_used = 0;
        m_inner_has_tuple = false;
        m_has_current_tuple = false;  // Reset for first next_tuple() call

        // Load first block of outer tuples
        load_next_outer_block();

        if (m_outer_block.empty())
        {
            m_at_end = true;
            return;
        }

        // Get first inner tuple
        m_inner_has_tuple = get_child(1)->next_tuple();
        if (!m_inner_has_tuple)
        {
            m_at_end = true;
        }
    }

    Datum
    CartesianProductState::save_position() const
    {
        // Check for "after last" state first (at_end takes precedence)
        if (m_at_end || m_outer_block.empty() || m_outer_block_idx >= m_outer_block.size())
        {
            // After last tuple - use sentinel UINT64_MAX - 1
            Datum d[3] = {
                Datum::From(UINT64_MAX - 1),
                get_child(0)->save_position(),
                get_child(1)->save_position()};
            return DataArray::From(d, 3);
        }

        // Check if we're in a valid state (must have called next_tuple successfully)
        if (!m_initialized || !m_has_current_tuple)
        {
            // Before first tuple - use sentinel UINT64_MAX
            Datum d[3] = {
                Datum::From(UINT64_MAX),
                get_child(0)->save_position(),
                get_child(1)->save_position()};
            return DataArray::From(d, 3);
        }

        // Save: global outer index and child positions
        Datum d[3] = {
            Datum::From((uint64_t)m_global_outer_idx),
            get_child(0)->save_position(),
            get_child(1)->save_position()};
        return DataArray::From(d, 3);
    }

    bool
    CartesianProductState::rewind(DatumRef saved_position)
    {
        uint64_t saved_global_idx = DataArray::GetDatum(saved_position, 0).GetUInt64();
        Datum outer_spos = DataArray::GetDatum(saved_position, 1);
        Datum inner_spos = DataArray::GetDatum(saved_position, 2);

        // Check for invalid position sentinels
        if (saved_global_idx == UINT64_MAX)
        {
            // Before first tuple - reset to beginning before returning false
            rewind();
            return false;
        }

        if (saved_global_idx == UINT64_MAX - 1)
        {
            // After last tuple - set to end state before returning false
            m_at_end = true;
            m_has_current_tuple = false;
            m_outer_block.clear();
            m_outer_block_storage.clear();
            m_current_record.clear();
            // Rewind children to end as well
            get_child(0)->rewind();
            while (get_child(0)->next_tuple())
            {
                // Exhaust outer
            }
            get_child(1)->rewind();
            while (get_child(1)->next_tuple())
            {
                // Exhaust inner
            }
            return false;
        }

        // Save current state in case we need to restore it
        Datum saved_inner_pos = get_child(1)->save_position();
        Datum saved_outer_pos = get_child(0)->save_position();
        size_t saved_block_idx = m_outer_block_idx;
        size_t saved_global_idx_current = m_global_outer_idx;
        bool saved_at_end = m_at_end;

        // Validate child positions first
        // Try inner first
        if (!get_child(1)->rewind(inner_spos))
        {
            // Invalid position - reset to beginning before returning false
            rewind();
            return false;
        }

        // Try to rewind outer to saved position
        if (!get_child(0)->rewind(outer_spos))
        {
            // Invalid position - reset to beginning before returning false
            rewind();
            return false;
        }

        // Now we need to reload the outer block to get to the block containing the saved position
        // Rewind outer to beginning
        get_child(0)->rewind();
        m_outer_block.clear();
        m_outer_block_storage.clear();
        m_global_outer_idx = 0;

        // Keep loading blocks until we reach the block that contains the saved_global_idx
        bool found = false;
        while (true)
        {
            size_t block_start_idx = m_global_outer_idx;

            // Load next block
            load_next_outer_block();

            if (m_outer_block.empty())
            {
                // No more tuples - saved position was invalid
                // Reset to beginning before returning false
                rewind();
                return false;
            }

            size_t block_end_idx = block_start_idx + m_outer_block.size();

            // Check if saved_global_idx falls within this block
            if (saved_global_idx >= block_start_idx && saved_global_idx < block_end_idx)
            {
                // Found the right block!
                m_outer_block_idx = saved_global_idx - block_start_idx;
                m_global_outer_idx = saved_global_idx;
                found = true;
                break;
            }

            // Move to next block
            m_global_outer_idx = block_end_idx;
        }

        if (!found || m_outer_block_idx >= m_outer_block.size())
        {
            // Invalid position - reset to beginning before returning false
            rewind();
            return false;
        }

        // Rewind inner to saved position again (we already validated it above)
        // The inner child should already be positioned at the saved tuple after rewind
        if (!get_child(1)->rewind(inner_spos))
        {
            // This shouldn't fail since we already validated, but just in case
            // Reset to beginning before returning false
            rewind();
            return false;
        }
        
        m_inner_has_tuple = true;  // We have a valid inner tuple at saved position
        m_at_end = false;
        m_has_current_tuple = true;
        return true;
    }

}
