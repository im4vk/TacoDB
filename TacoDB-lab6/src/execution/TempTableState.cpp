#include "execution/TempTableState.h"
#include <cstdio>

namespace taco
{

    TempTableState::TempTableState(const TempTable *plan)
        : PlanExecState(TAG(TempTableState)), m_plan(plan), m_current_index(0)
    {
        // Initialize with iterator before the first record
    }

    TempTableState::~TempTableState()
    {
        // Cleanup handled automatically
    }

    void
    TempTableState::node_properties_to_string(std::string &buf, int indent) const
    {
        // For debugging purpose, you can implement it base on your need.
    }

    void
    TempTableState::init()
    {
        // Start from the beginning
        m_current_index = 0;
    }

    bool
    TempTableState::next_tuple()
    {
        (void)m_plan;

        // Check if there are more records
        if (m_current_index >= m_plan->m_records.size())
        {
            return false;
        }

        // Get the current record and convert to NullableDatumRef
        const std::vector<Datum> &record = m_plan->m_records[m_current_index];
        m_current_record.clear();
        m_current_record.reserve(record.size());

        for (const Datum &datum : record)
        {
            m_current_record.emplace_back(datum);
        }

        (void)m_current_record;

        // Move to next record for the next call
        m_current_index++;

        return true;
    }

    std::vector<NullableDatumRef>
    TempTableState::get_record()
    {
        // Return the current cached record
        return m_current_record;
    }

    void
    TempTableState::close()
    {
        // Clear the current record cache
        m_current_record.clear();
    }

    void
    TempTableState::rewind()
    {
        // Reset to the beginning
        m_current_index = 0;
        m_current_record.clear();
    }

    Datum
    TempTableState::save_position() const
    {
        // Save the current position as a uint64
        // Subtract 1 because m_current_index is already incremented after next_tuple
        uint64_t position = (m_current_index > 0) ? m_current_index - 1 : 0;
        return Datum::From(position);
    }

    bool
    TempTableState::rewind(DatumRef saved_position)
    {
        // Restore to the saved position
        uint64_t position = saved_position.GetUInt64();

        // Validate the position - must be a valid record index
        if (position >= m_plan->m_records.size())
        {
            return false;
        }

        // After rewind, get_record() should return the record at 'position',
        // and next_tuple() should advance to 'position + 1'.
        // So we set m_current_index to position + 1 (next record to return)
        // and populate m_current_record with the record at 'position'.
        m_current_index = position + 1;
        
        // Populate m_current_record with the saved record
        const std::vector<Datum> &record = m_plan->m_records[position];
        m_current_record.clear();
        m_current_record.reserve(record.size());
        for (const Datum &datum : record)
        {
            m_current_record.emplace_back(datum);
        }

        return true;
    }

}
