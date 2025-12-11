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
    // Save the child's position - we don't need to save our own count
    // because rewinding will reset it anyway
    return get_input_as<PlanExecState>(0)->save_position();
}

bool
LimitState::rewind(DatumRef saved_position) {
    // Rewind the child to its saved position and reset our count
    m_count_returned = 0;
    return get_input_as<PlanExecState>(0)->rewind(saved_position);
}


}