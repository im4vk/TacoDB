#include "execution/IndexNestedLoopState.h"
#include "plan/IndexNestedLoop.h"
#include "catalog/CatCache.h"
#include "storage/Table.h"
#include "index/IndexKey.h"
#include "index/tuple_compare.h"

namespace taco
{

    IndexNestedLoopState::IndexNestedLoopState(const IndexNestedLoop *plan,
                                               std::unique_ptr<PlanExecState> &&outer_state)
        : PlanExecState(TAG(IndexNestedLoopState), std::move(outer_state)), m_plan(plan), m_inner_idx(nullptr), m_inner_iter(nullptr), m_inner_table(nullptr), m_inner_table_schema(nullptr), m_index_key_schema(nullptr), m_initialized(false), m_at_end(false), m_has_current_tuple(false), m_outer_has_tuple(false)
    {
    }

    void
    IndexNestedLoopState::ResetInnerIterator()
    {
        if (m_inner_iter)
        {
            m_inner_iter->EndScan();
            m_inner_iter = nullptr;
        }
        m_active_lower_key.reset();
        m_active_upper_key.reset();
        m_key_data_buffer.clear();
    }

    void
    IndexNestedLoopState::PrepareKeyStorage(size_t num_keys_needed)
    {
        if (num_keys_needed == 0)
        {
            m_key_data_buffer.clear();
            return;
        }
        if (m_key_data_buffer.capacity() < num_keys_needed)
        {
            m_key_data_buffer.reserve(num_keys_needed);
        }
        m_key_data_buffer.clear();
    }

    IndexNestedLoopState::~IndexNestedLoopState()
    {
        ResetInnerIterator();
    }

    void
    IndexNestedLoopState::node_properties_to_string(std::string &buf,
                                                    int indent) const
    {
    }

    void
    IndexNestedLoopState::init()
    {
        // Initialize outer child
        get_child(0)->init();

        // Create index for inner relation
        m_inner_idx = Index::Create(m_plan->m_inner_idxdesc);

        // Get inner table
        Oid inner_tabid = m_plan->m_inner_idxdesc->GetIndexEntry()->idxtabid();
        std::shared_ptr<const TableDesc> inner_tabdesc = g_catcache->FindTableDesc(inner_tabid);
        m_inner_table = Table::Create(inner_tabdesc);
        m_inner_table_schema = m_inner_table->GetTableDesc()->GetSchema();
        m_index_key_schema = m_plan->m_inner_idxdesc->GetKeySchema();
        if (m_index_key_schema)
        {
            PrepareKeyStorage(m_index_key_schema->GetNumFields() * 2);
        }

        m_initialized = true;
        m_at_end = false;
        m_has_current_tuple = false;
        m_outer_has_tuple = false;
        m_inner_iter = nullptr;
    }

    bool
    IndexNestedLoopState::next_tuple()
    {
        if (!m_initialized || m_at_end)
        {
            m_has_current_tuple = false;
            return false;
        }

        while (true)
        {
            // Try to get next inner tuple for current outer tuple
            if (m_inner_iter)
            {
                if (m_inner_iter->Next() && m_inner_iter->IsAtValidItem())
                {
                    // Fetch heap record
                    RecordId inner_recid = m_inner_iter->GetCurrentRecordId();
                    Table::Iterator table_iter = m_inner_table->StartScanFrom(inner_recid);

                    if (table_iter.Next() && table_iter.IsAtValidRecord())
                    {
                        const Record &inner_rec = table_iter.GetCurrentRecord();

                        // Deserialize inner record
                        m_current_inner_data = m_inner_table_schema->DissemblePayload(inner_rec.GetData());

                        // Concatenate outer and inner records
                        m_current_record.clear();
                        m_current_record.reserve(m_current_outer_record.size() + m_current_inner_data.size());
                        for (const auto &d : m_current_outer_record)
                        {
                            m_current_record.emplace_back(d);
                        }
                        for (const auto &d : m_current_inner_data)
                        {
                            m_current_record.emplace_back(d);
                        }

                        m_has_current_tuple = true;
                        return true;
                    }
                }

                // Inner iterator exhausted for this outer tuple
                ResetInnerIterator();
            }

            // Advance outer
            m_outer_has_tuple = get_child(0)->next_tuple();
            if (!m_outer_has_tuple)
            {
                m_at_end = true;
                m_has_current_tuple = false;
                return false;
            }

            // Get current outer record
            m_current_outer_record = get_child(0)->get_record();

            // Evaluate join expressions on outer record to build search keys
            std::vector<Datum> key_values;
            size_t num_exprs = m_plan->m_joinexprs_outer.size();

            // Build key values from join expressions
            for (size_t i = 0; i < num_exprs; ++i)
            {
                if (m_plan->m_joinexprs_outer[i])
                {
                    Datum val = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                    key_values.push_back(std::move(val));
                }
                else
                {
                    // Null expression means no lower bound for this key
                    break;
                }
            }

            // Build lower and upper keys for index scan
            bool lower_isstrict = m_plan->m_lower_isstrict;
            bool upper_isstrict = m_plan->m_upper_isstrict;

            // Determine if we have a lower bound
            bool has_lower = !key_values.empty() && m_plan->m_joinexprs_outer.back() != nullptr;

            // Build keys - evaluate upper expression first if it exists
            if (m_plan->m_upper_expr)
            {
                // Evaluate upper expression
                Datum upper_val = m_plan->m_upper_expr->Eval(m_current_outer_record);

                // Build lower and upper key values
                std::vector<Datum> lower_key_values;
                std::vector<Datum> upper_key_values;

                // Move all but last element to both vectors
                for (size_t i = 0; i + 1 < key_values.size(); ++i)
                {
                    // Re-evaluate expression for each key
                    Datum val1 = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                    Datum val2 = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                    lower_key_values.push_back(std::move(val1));
                    upper_key_values.push_back(std::move(val2));
                }

                // Add lower and upper bound for last key
                lower_key_values.push_back(std::move(key_values.back()));
                upper_key_values.push_back(std::move(upper_val));

                size_t capacity_hint = m_index_key_schema ? (size_t)m_index_key_schema->GetNumFields() * 2 : 0;
                PrepareKeyStorage(capacity_hint);
                m_active_lower_key = IndexKey::Create(lower_key_values);
                m_active_upper_key = IndexKey::Create(upper_key_values);
                if (m_index_key_schema)
                {
                    m_active_lower_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
                    m_active_upper_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
                }

                m_inner_iter = m_inner_idx->StartScan(
                    m_active_lower_key.get(), lower_isstrict,
                    m_active_upper_key.get(), upper_isstrict);
            }
            else if (has_lower)
            {
                // No upper expression, use same key for lower and upper (equality)
                size_t capacity_hint = m_index_key_schema ? (size_t)m_index_key_schema->GetNumFields() * 2 : 0;
                PrepareKeyStorage(capacity_hint);
                m_active_lower_key = IndexKey::Create(key_values);

                // Re-evaluate all expressions for upper key
                std::vector<Datum> upper_key_values;
                upper_key_values.reserve(key_values.size());
                for (size_t i = 0; i < key_values.size(); ++i)
                {
                    if (m_plan->m_joinexprs_outer[i])
                    {
                        upper_key_values.push_back(m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record));
                    }
                }
                m_active_upper_key = IndexKey::Create(upper_key_values);

                if (m_index_key_schema)
                {
                    m_active_lower_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
                    m_active_upper_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
                }

                m_inner_iter = m_inner_idx->StartScan(
                    m_active_lower_key.get(), lower_isstrict,
                    m_active_upper_key.get(), upper_isstrict);
            }
            else
            {
                // No bounds, scan all
                m_active_lower_key.reset();
                m_active_upper_key.reset();
                PrepareKeyStorage(0);
                m_inner_iter = m_inner_idx->StartScan(nullptr, false, nullptr, false);
            }
        }
    }

    std::vector<NullableDatumRef>
    IndexNestedLoopState::get_record()
    {
        return m_current_record;
    }

    void
    IndexNestedLoopState::close()
    {
        ResetInnerIterator();

        get_child(0)->close();

        m_current_outer_record.clear();
        m_current_inner_data.clear();
        m_current_record.clear();
    }

    void
    IndexNestedLoopState::rewind()
    {
        ResetInnerIterator();

        get_child(0)->rewind();

        m_at_end = false;
        m_has_current_tuple = false;
        m_outer_has_tuple = false;
        m_current_outer_record.clear();
        m_current_inner_data.clear();
        m_current_record.clear();
    }

    Datum
    IndexNestedLoopState::save_position() const
    {
        // Save outer position and current inner position (if any)
        Datum outer_pos = get_child(0)->save_position();
        if (!m_has_current_tuple || !m_inner_iter || !m_inner_iter->IsAtValidItem())
        {
            // No current inner tuple, just save outer position
            Datum d[2] = {
                std::move(outer_pos),
                Datum::FromNull()};
            return DataArray::From(d, 2);
        }

        // Save current inner key and recid
        const Record &inner_key_rec = m_inner_iter->GetCurrentItem();
        RecordId inner_recid = m_inner_iter->GetCurrentRecordId();

        // Serialize inner key
        const Schema *key_schema = m_plan->m_inner_idxdesc->GetKeySchema();
        std::vector<Datum> key_values = key_schema->DissemblePayload(inner_key_rec.GetData());
        // Create DataArray with: outer_pos, num_key_fields, key_fields..., recid
        std::vector<Datum> data_vec;
        data_vec.push_back(std::move(outer_pos));
        data_vec.push_back(Datum::From((uint64_t)key_values.size()));
        for (auto &kv : key_values)
        {
            data_vec.push_back(std::move(kv));
        }
        data_vec.push_back(Datum::From(inner_recid.pid));
        data_vec.push_back(Datum::From((uint64_t)inner_recid.sid));

        return DataArray::From(data_vec.data(), data_vec.size());
    }

    bool
    IndexNestedLoopState::rewind(DatumRef saved_position)
    {
        if (saved_position.isnull())
        {
            // Reset to initial state (match test expectations that a null saved
            // position causes rewind to beginning but returns false)
            rewind();
            return false;
        }

        // Extract outer position
        Datum outer_pos = DataArray::GetDatum(saved_position, 0);
        Datum inner_key_marker = DataArray::GetDatum(saved_position, 1);

        auto clear_state_no_current_tuple = [this]() {
            ResetInnerIterator();
            m_at_end = false;
            m_has_current_tuple = false;
            m_outer_has_tuple = false;
            m_current_outer_record.clear();
            m_current_inner_data.clear();
            m_current_record.clear();
        };

        // Check if we had an inner position
        if (inner_key_marker.isnull())
        {
            // No inner position saved - rewind to outer start (or saved spot)
            if (outer_pos.isnull())
            {
                get_child(0)->rewind();
            }
            else if (!get_child(0)->rewind(outer_pos))
            {
                return false;
            }

            clear_state_no_current_tuple();
            return false;
        }

        // We have an inner position - need to restore full state
        // Rewind outer first
        bool outer_rewind_success;
        if (outer_pos.isnull())
        {
            get_child(0)->rewind();
            outer_rewind_success = true;
        }
        else
        {
            outer_rewind_success = get_child(0)->rewind(outer_pos);
        }

        if (!outer_rewind_success)
        {
            return false;
        }

        // After rewind(saved_pos), the outer child is positioned AT the saved tuple.
        // Do NOT call next_tuple() - that would advance past the saved position.
        // Just call get_record() to get the tuple at the saved position.
        m_current_outer_record = get_child(0)->get_record();
        m_outer_has_tuple = true;
        if (m_current_outer_record.empty())
        {
            return false;
        }

        // Extract inner key and recid
        uint64_t num_key_fields = inner_key_marker.GetUInt64();
        size_t expected_array_len = 2 + num_key_fields + 2;
        if (DataArray::GetArrayLength(saved_position) < expected_array_len)
        {
            return false;
        }

        // Build vector of DatumRef for creating the IndexKey
        std::vector<Datum> key_values;
        key_values.reserve(num_key_fields);
        for (uint64_t i = 0; i < num_key_fields; ++i)
        {
            key_values.emplace_back(DataArray::GetDatum(saved_position, 2 + i));
        }

        PageNumber saved_pageid = DataArray::GetDatum(saved_position, 2 + num_key_fields).GetUInt32();
        SlotId saved_slotid = DataArray::GetDatum(saved_position, 3 + num_key_fields).GetUInt64();
        RecordId saved_recid{saved_pageid, saved_slotid};

        // End any existing scan first
        ResetInnerIterator();

        // Start index scan from saved key. Use the same key as upper bound so
        // the scan is constrained to the equality range (prevents scanning
        // beyond the intended key and producing extra tuples).
        size_t capacity_hint = m_index_key_schema ? (size_t)m_index_key_schema->GetNumFields() * 2 : 0;
        PrepareKeyStorage(capacity_hint);
        m_active_lower_key = IndexKey::Create(key_values);
        m_active_upper_key = IndexKey::Create(key_values);
        if (m_index_key_schema)
        {
            m_active_lower_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
            m_active_upper_key->DeepCopy(m_index_key_schema, m_key_data_buffer);
        }

        // Use plan-configured strictness flags for lower/upper bounds
        bool lower_isstrict = m_plan->m_lower_isstrict;
        bool upper_isstrict = m_plan->m_upper_isstrict;

        m_inner_iter = m_inner_idx->StartScan(m_active_lower_key.get(), lower_isstrict, m_active_upper_key.get(), upper_isstrict);

        // Scan linearly to find the saved recid
        int scan_count = 0;
        while (m_inner_iter->Next() && m_inner_iter->IsAtValidItem())
        {
            RecordId current_recid = m_inner_iter->GetCurrentRecordId();
            scan_count++;

            if (current_recid == saved_recid)
            {

                // Found the saved position, fetch heap record
                Table::Iterator table_iter = m_inner_table->StartScanFrom(current_recid);

                if (table_iter.Next() && table_iter.IsAtValidRecord())
                {
                    const Record &inner_rec = table_iter.GetCurrentRecord();

                    // Deserialize inner record
                    m_current_inner_data = m_inner_table_schema->DissemblePayload(inner_rec.GetData());
                    // Concatenate outer and inner records
                    m_current_record.clear();
                    m_current_record.reserve(m_current_outer_record.size() + m_current_inner_data.size());
                    for (const auto &d : m_current_outer_record)
                    {
                        m_current_record.emplace_back(d);
                    }
                    for (const auto &d : m_current_inner_data)
                    {
                        m_current_record.emplace_back(d);
                    }
                    m_has_current_tuple = true;
                    m_at_end = false;
                    // Ensure inner iterator reports a valid current item.
                    // Some index implementations might not have IsAtValidItem() set
                    // after a manual linear scan; try to advance/validate once.
                    if (!m_inner_iter->IsAtValidItem())
                    {
                        // try once to advance to sync iterator state
                        (void)m_inner_iter->Next();
                    }
                    return true;
                }
                else
                {
                }
            }

            if (scan_count > 100)
            {
                break;
            }
        }

        // Couldn't find the saved recid
        return false;
    }

} // namespace taco
