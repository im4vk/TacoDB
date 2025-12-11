#include "execution/SortState.h"
#include "catalog/systables/Type.h"

#include <absl/flags/flag.h>

ABSL_FLAG(size_t, sort_nways, 8,
          "performs n-way external sorting in the sort operator");

namespace taco
{

    // Helper class to wrap PlanExecState as an ItemIterator
    class PlanExecStateIterator : public ItemIterator
    {
    public:
        PlanExecStateIterator(PlanExecState *child, const Schema *schema)
            : m_child(child), m_schema(schema)
        {
            m_child->init();
        }

        ~PlanExecStateIterator() override
        {
            // Don't close the child here as it's owned by SortState
        }

        bool Next() override
        {
            if (!m_child->next_tuple())
            {
                return false;
            }

            // Get the record and serialize it
            // Clear the buffer before writing to ensure correct serialization
            m_buffer.clear();
            std::vector<NullableDatumRef> record = m_child->get_record();
            m_reclen = m_schema->WritePayloadToBuffer(record, m_buffer);
            return true;
        }

        const char *GetCurrentItem(FieldOffset &p_reclen) override
        {
            p_reclen = m_reclen;
            return m_buffer.data();
        }

        bool SupportsRewind() const override
        {
            return false; // Input iterator doesn't need to support rewind
        }

        uint64_t SavePosition() const override
        {
            return 0; // Not supported
        }

        void Rewind(uint64_t pos) override
        {
            // Not supported
        }

        void EndScan() override
        {
            // No-op
        }

    private:
        PlanExecState *m_child;
        const Schema *m_schema;
        maxaligned_char_buf m_buffer;
        FieldOffset m_reclen;
    };

    SortState::SortState(const Sort *plan,
                         std::unique_ptr<PlanExecState> &&child)
        : PlanExecState(TAG(SortState), std::move(child)), m_plan(plan)
    {
        // ExternalSort will be created on init()
    }

    SortState::~SortState()
    {
        // Cleanup handled automatically
    }

    void
    SortState::init()
    {
        // Get the sort configuration
        size_t merge_ways = absl::GetFlag(FLAGS_sort_nways);

        // Create the ExternalSort instance
        m_ext_sort = ExternalSort::Create(m_plan->m_cmp, merge_ways);

        // Create an ItemIterator from the child
        PlanExecState *child = get_input_as<PlanExecState>(0);
        const Schema *schema = m_plan->get_output_schema();
        PlanExecStateIterator input_iter(child, schema);

        // Sort the input
        m_sorted_iter = m_ext_sort->Sort(&input_iter);

        // Clear current record
        m_current_record_data.clear();
        m_current_record.clear();
    }

    bool
    SortState::next_tuple()
    {
        if (!m_sorted_iter)
        {
            return false;
        }

        // Get the next sorted item
        if (!m_sorted_iter->Next())
        {
            return false;
        }

        // Get the serialized record
        FieldOffset reclen;
        const char *serialized_record = m_sorted_iter->GetCurrentItem(reclen);

        // Deserialize the record
        const Schema *schema = m_plan->get_output_schema();
        m_current_record_data = schema->DissemblePayload(serialized_record);

        // Create references to the stored data
        m_current_record.clear();
        m_current_record.reserve(m_current_record_data.size());
        for (const auto &datum : m_current_record_data)
        {
            m_current_record.emplace_back(datum);
        }

        return true;
    }

    void
    SortState::node_properties_to_string(std::string &buf, int indent) const
    {
        // For debugging purpose, you can implement it base on your need.
    }

    std::vector<NullableDatumRef>
    SortState::get_record()
    {
        return m_current_record;
    }

    void
    SortState::close()
    {
        // End the sorted iterator
        if (m_sorted_iter)
        {
            m_sorted_iter->EndScan();
            m_sorted_iter.reset();
        }

        // Close the child
        get_input_as<PlanExecState>(0)->close();

        m_current_record_data.clear();
        m_current_record.clear();
    }

    void
    SortState::rewind()
    {
        // Rewind the sorted iterator to the beginning
        if (m_sorted_iter && m_sorted_iter->SupportsRewind())
        {
            m_sorted_iter->Rewind(0);
            m_current_record_data.clear();
            m_current_record.clear();
        }
        else
        {
            // If rewind is not supported, re-initialize
            init();
        }
    }

    Datum
    SortState::save_position() const
    {
        if (m_sorted_iter && m_sorted_iter->SupportsRewind())
        {
            uint64_t pos = m_sorted_iter->SavePosition();
            return Datum::From(pos);
        }
        return Datum::FromNull();
    }

    bool
    SortState::rewind(DatumRef saved_position)
    {
        if (m_sorted_iter && m_sorted_iter->SupportsRewind() && !saved_position.isnull())
        {
            uint64_t pos = saved_position.GetUInt64();
            m_sorted_iter->Rewind(pos);
            m_current_record_data.clear();
            m_current_record.clear();
            return true;
        }
        return false;
    }

}