#include "plan/Limit.h"
#include "execution/LimitState.h"
#include "catalog/systables/initoids.h"

#include <absl/strings/str_format.h>

namespace taco {

Limit::Limit(std::unique_ptr<PlanNode>&& child, size_t cnt)
: PlanNode(TAG(Limit), std::move(child))
, m_count(cnt)
{
    // Store the limit count
}

std::unique_ptr<Limit>
Limit::Create(std::unique_ptr<PlanNode>&& child, size_t cnt) {
    return absl::WrapUnique(new Limit(std::move(child), cnt));
}

Limit::~Limit() {
    // Cleanup handled automatically
}

void
Limit::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
Limit::create_exec_state() const {
    // Create the child execution state
    std::unique_ptr<PlanExecState> child_state = 
        get_input_as<PlanNode>(0)->create_exec_state();
    
    return absl::WrapUnique(new LimitState(this, std::move(child_state)));
}

const Schema*
Limit::get_output_schema() const {
    // Limit doesn't change the schema
    return get_input_as<PlanNode>(0)->get_output_schema();
}


}
