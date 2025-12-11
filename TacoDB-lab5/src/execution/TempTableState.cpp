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
    std::cout << "[DEBUG] TempTableState::get_record() returning " 
             << m_current_record.size() << " fields" << std::endl;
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
    // But if m_current_index is 0, we haven't called next_tuple yet (invalid position)
    // If m_current_index > size, we've exhausted all tuples (invalid position)
    if (m_current_index == 0 || m_current_index > m_plan->m_records.size()) {
        // Use UINT64_MAX as sentinel for invalid position
        return Datum::From(UINT64_MAX);
    }
    
    uint64_t position = m_current_index - 1;
    return Datum::From(position);
}

bool
TempTableState::rewind(DatumRef saved_position) {
    // Restore to the saved position
    uint64_t position = saved_position.GetUInt64();
    
    std::cout << "[DEBUG] TempTableState::rewind() called with position=" << position << std::endl;
    
    // Check for invalid position sentinel
    if (position == UINT64_MAX) {
        std::cout << "[DEBUG] TempTableState::rewind() - invalid sentinel, returning false" << std::endl;
        return false;
    }
    
    // Validate the position - it must be a valid record index
    if (position >= m_plan->m_records.size()) {
        std::cout << "[DEBUG] TempTableState::rewind() - position >= size (" 
                 << m_plan->m_records.size() << "), returning false" << std::endl;
        return false;
    }
    
    // Set index to the position (note: next_tuple increments it, so we set it here)
    m_current_index = position;
    
    // Load the record at this position
    const std::vector<Datum>& record = m_plan->m_records[position];
    std::cout << "[DEBUG] TempTableState::rewind() - record at position has " 
             << record.size() << " fields" << std::endl;
    
    m_current_record.clear();
    m_current_record.reserve(record.size());
    
    for (const Datum& datum : record) {
        m_current_record.emplace_back(datum);
    }
    
    std::cout << "[DEBUG] TempTableState::rewind() - m_current_record now has " 
             << m_current_record.size() << " fields" << std::endl;
    
    // Increment for next call to next_tuple()
    m_current_index++;
    
    return true;
}

}
