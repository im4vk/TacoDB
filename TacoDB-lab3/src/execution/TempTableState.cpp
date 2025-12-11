#include "execution/TempTableState.h"

namespace taco {

TempTableState::TempTableState(const TempTable* plan)
: PlanExecState(TAG(TempTableState)), m_plan(plan), m_current_index(0)
{
    // Initialize with iterator before the first record
}

TempTableState::~TempTableState() {
    // Cleanup handled automatically
}

void
TempTableState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

void
TempTableState::init() {
    // Start from the beginning
    m_current_index = 0;
}

bool
TempTableState::next_tuple() {
    // Check if there are more records
    if (m_current_index >= m_plan->m_records.size()) {
        return false;
    }
    
    // Get the current record and convert to NullableDatumRef
    const std::vector<Datum>& record = m_plan->m_records[m_current_index];
    m_current_record.clear();
    m_current_record.reserve(record.size());
    
    for (const Datum& datum : record) {
        m_current_record.emplace_back(datum);
    }
    
    // Move to next record for the next call
    m_current_index++;
    
    return true;
}

std::vector<NullableDatumRef>
TempTableState::get_record() {
    // Return the current cached record
    return m_current_record;
}

void
TempTableState::close() {
    // Clear the current record cache
    m_current_record.clear();
}

void
TempTableState::rewind() {
    // Reset to the beginning
    m_current_index = 0;
    m_current_record.clear();
}

Datum
TempTableState::save_position() const {
    // Save the current position as a uint64
    // Subtract 1 because m_current_index is already incremented after next_tuple
    uint64_t position = (m_current_index > 0) ? m_current_index - 1 : 0;
    return Datum::From(position);
}

bool
TempTableState::rewind(DatumRef saved_position) {
    // Restore to the saved position
    uint64_t position = saved_position.GetUInt64();
    
    // Validate the position
    if (position > m_plan->m_records.size()) {
        return false;
    }
    
    m_current_index = position;
    m_current_record.clear();
    
    return true;
}

}
