#include "plan/Projection.h"
#include "execution/ProjectionState.h"

namespace taco {

Projection::Projection(std::unique_ptr<PlanNode>&& child,
                       std::vector<std::unique_ptr<ExprNode>>&& exprs)
: PlanNode(TAG(Projection), std::move(child))
, m_exprs(std::move(exprs))
{
    // Derive the output schema from expression return types
    std::vector<Oid> typids;
    std::vector<uint64_t> typparams;
    std::vector<bool> isnullables;
    
    for (const auto& expr : m_exprs) {
        auto typ = expr->ReturnType();
        typids.push_back(typ->typid());
        // Most types don't use typparam, use 0 as default
        typparams.push_back(0);
        // Expressions can generally return null
        isnullables.push_back(true);
    }
    
    // Create a schema with the derived types (without field names)
    m_schema.reset(Schema::Create(typids, typparams, isnullables));
    // Compute the layout so the schema can serialize/deserialize records
    m_schema->ComputeLayout();
}

std::unique_ptr<Projection>
Projection::Create(std::unique_ptr<PlanNode>&& child,
                   std::vector<std::unique_ptr<ExprNode>>&& exprs) {

    return absl::WrapUnique(new Projection(std::move(child), std::move(exprs)));
}

Projection::~Projection() {
    // Cleanup handled automatically
}

void
Projection::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState> Projection::create_exec_state() const {
    // Create the child execution state
    std::unique_ptr<PlanExecState> child_state = 
        get_input_as<PlanNode>(0)->create_exec_state();
    
    return absl::WrapUnique(new ProjectionState(this, std::move(child_state)));
}

const Schema*
Projection::get_output_schema() const {
    return m_schema.get();
}



}
