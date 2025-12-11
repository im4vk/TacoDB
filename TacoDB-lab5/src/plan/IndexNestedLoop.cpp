#include "plan/IndexNestedLoop.h"

#include "expr/optypes.h"
#include "catalog/CatCache.h"
#include "execution/IndexNestedLoopState.h"
#include "utils/builtin_funcs.h"

namespace taco {

IndexNestedLoop::IndexNestedLoop(
    std::unique_ptr<PlanNode>&& outer,
    std::shared_ptr<const IndexDesc> inner_idxdesc,
    std::vector<std::unique_ptr<ExprNode>>&& joinexprs_outer,
    std::unique_ptr<ExprNode>&& upper_expr,
    bool lower_isstrict,
    bool upper_isstrict)
: PlanNode(TAG(IndexNestedLoop), std::move(outer))
, m_inner_idxdesc(inner_idxdesc)
, m_joinexprs_outer(std::move(joinexprs_outer))
, m_upper_expr(std::move(upper_expr))
, m_lower_isstrict(lower_isstrict)
, m_upper_isstrict(upper_isstrict)
, m_output_schema(nullptr)
{
    // Combine the schemas from outer and inner table
    const Schema* outer_schema = get_child(0)->get_output_schema();
    
    // Get inner table descriptor from index descriptor
    Oid inner_tabid = m_inner_idxdesc->GetIndexEntry()->idxtabid();
    std::shared_ptr<const TableDesc> inner_tabdesc = g_catcache->FindTableDesc(inner_tabid);
    const Schema* inner_schema = inner_tabdesc->GetSchema();
    
    m_output_schema = Schema::Combine(outer_schema, inner_schema);
}

std::unique_ptr<IndexNestedLoop>
IndexNestedLoop::Create(
    std::unique_ptr<PlanNode>&& outer,
    std::shared_ptr<const IndexDesc> inner_idxdesc,
    std::vector<std::unique_ptr<ExprNode>>&& joinexprs_outer,
    std::unique_ptr<ExprNode>&& upper_expr,
    bool lower_isstrict,
    bool upper_isstrict) {
    return absl::WrapUnique(
        new IndexNestedLoop(std::move(outer), inner_idxdesc,
                           std::move(joinexprs_outer), std::move(upper_expr),
                           lower_isstrict, upper_isstrict));
}

IndexNestedLoop::~IndexNestedLoop() {
    delete m_output_schema;
}

void
IndexNestedLoop::node_properties_to_string(std::string &buf, int indent) const {
    // optionally implement it for debugging
}

std::unique_ptr<PlanExecState>
IndexNestedLoop::create_exec_state() const {
    // Create execution state for outer child
    auto outer_state = get_child(0)->create_exec_state();
    
    return absl::WrapUnique(
        new IndexNestedLoopState(this, std::move(outer_state)));
}

const Schema *
IndexNestedLoop::get_output_schema() const {
    return m_output_schema;
}

}   // namespace taco

