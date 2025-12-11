#include "plan/MergeJoin.h"
#include "execution/MergeJoinState.h"
#include "catalog/CatCache.h"
#include "catalog/Schema.h"
#include "expr/optypes.h"
#include "utils/builtin_funcs.h"

namespace taco {

MergeJoin::MergeJoin(std::unique_ptr<PlanNode>&& outer,
                     std::unique_ptr<PlanNode>&& inner,
                     std::vector<std::unique_ptr<ExprNode>>&& joinexprs_outer,
                     std::vector<std::unique_ptr<ExprNode>>&& joinexprs_inner)
: PlanNode(TAG(MergeJoin), std::move(outer), std::move(inner))
, m_output_schema(nullptr)
, m_joinexprs_outer(std::move(joinexprs_outer))
, m_joinexprs_inner(std::move(joinexprs_inner))
{
    // Combine the schemas from outer and inner children
    const Schema* outer_schema = get_child(0)->get_output_schema();
    const Schema* inner_schema = get_child(1)->get_output_schema();
    m_output_schema = Schema::Combine(outer_schema, inner_schema);
}

std::unique_ptr<MergeJoin>
MergeJoin::Create(std::unique_ptr<PlanNode> &&outer,
                  std::unique_ptr<PlanNode> &&inner,
                  std::vector<std::unique_ptr<ExprNode>> &&joinexprs_outer,
                  std::vector<std::unique_ptr<ExprNode>> &&joinexprs_inner) {
    return absl::WrapUnique(
        new MergeJoin(std::move(outer), std::move(inner), 
                      std::move(joinexprs_outer), std::move(joinexprs_inner)));
}

MergeJoin::~MergeJoin() {
    delete m_output_schema;
}

void
MergeJoin::node_properties_to_string(std::string &buf, int indent) const {
    // optionally implement it for debugging
}

std::unique_ptr<PlanExecState>
MergeJoin::create_exec_state() const {
    // Create execution states for children
    auto outer_state = get_child(0)->create_exec_state();
    auto inner_state = get_child(1)->create_exec_state();
    
    return absl::WrapUnique(
        new MergeJoinState(this, std::move(outer_state), std::move(inner_state)));
}

const Schema*
MergeJoin::get_output_schema() const {
    return m_output_schema;
}

}   // namespace taco

