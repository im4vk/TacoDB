#include "execution/LimitState.h"

namespace taco {

LimitState::LimitState(const Limit* plan, std::unique_ptr<PlanExecState>&& child)
: PlanExecState(TAG(LimitState), std::move(child)), m_plan(plan), m_count_returned(0)
{
    // Initialize the count
}

LimitState::~LimitState() {
    // Cleanup handled automatically
}

void
LimitState::init() {
    // Initialize the child and reset the count
    get_input_as<PlanExecState>(0)->init();
    m_count_returned = 0;
}

bool
LimitState::next_tuple() {
    // Check if we've already returned enough records
    if (m_count_returned >= m_plan->m_count) {
        return false;
    }
    
    // Try to get the next record from the child
    PlanExecState* child = get_input_as<PlanExecState>(0);
    if (!child->next_tuple()) {
        return false;
    }
    
    // Increment the count and return true
    m_count_returned++;
    return true;
}

void
LimitState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::vector<NullableDatumRef>
LimitState::get_record() {
    // Return the current record from the child (schema is the same)
    return get_input_as<PlanExecState>(0)->get_record();
}


void
LimitState::close() {
    // Close the child execution state
    get_input_as<PlanExecState>(0)->close();
    m_count_returned = 0;
}

void
LimitState::rewind() {
    // Rewind the child and reset the count
    get_input_as<PlanExecState>(0)->rewind();
    m_count_returned = 0;
}

Datum
LimitState::save_position() const {
    // Save both the child's position and our count
    // Use DataArray to store multiple values
    Datum d[2] = {
        get_input_as<PlanExecState>(0)->save_position(),
        Datum::From(m_count_returned)
    };
    return DataArray::From(d, 2);
}

bool
LimitState::rewind(DatumRef saved_position) {
    // Extract the child position and our saved count
    DatumRef child_pos = DataArray::GetDatum(saved_position, 0);
    DatumRef count_datum = DataArray::GetDatum(saved_position, 1);
    
    // Restore the count
    m_count_returned = count_datum.GetUInt64();
    
    // Rewind the child to its saved position
    return get_input_as<PlanExecState>(0)->rewind(child_pos);
}


}