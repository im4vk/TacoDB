#include "execution/SelectionState.h"

namespace taco {

SelectionState::SelectionState(const Selection* plan, std::unique_ptr<PlanExecState>&& child)
: PlanExecState(TAG(SelectionState), std::move(child)), m_plan(plan)
{
    // Child execution state is stored in the base class
}

SelectionState::~SelectionState() {
    // Cleanup handled automatically
}

void
SelectionState::init() {
    // Initialize the child execution state
    get_input_as<PlanExecState>(0)->init();
}

bool
SelectionState::next_tuple() {
    PlanExecState* child = get_input_as<PlanExecState>(0);
    
    // Keep fetching tuples from the child until we find one that satisfies the condition
    while (child->next_tuple()) {
        // Get the current record from the child
        std::vector<NullableDatumRef> record = child->get_record();
        
        // Evaluate the selection condition
        Datum result = m_plan->m_cond->Eval(record);
        
        // Check if the condition is satisfied (true and not null)
        if (!result.isnull() && result.GetBool()) {
            return true;
        }
        // Otherwise, continue to the next record
    }
    
    // No more records satisfy the condition
    return false;
}

void
SelectionState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::vector<NullableDatumRef>
SelectionState::get_record() {
    // Return the current record from the child (schema is the same)
    return get_input_as<PlanExecState>(0)->get_record();
}


void
SelectionState::close() {
    // Close the child execution state
    get_input_as<PlanExecState>(0)->close();
}

void
SelectionState::rewind() {
    // Rewind the child execution state
    get_input_as<PlanExecState>(0)->rewind();
}

Datum
SelectionState::save_position() const {
    // Save the position of the child execution state
    return get_input_as<PlanExecState>(0)->save_position();
}

bool
SelectionState::rewind(DatumRef saved_position) {
    // Rewind the child to the saved position
    return get_input_as<PlanExecState>(0)->rewind(saved_position);
}


}
