#include "plan/Sort.h"
#include "catalog/CatCache.h"
#include "catalog/systables/Type.h"
#include "utils/builtin_funcs.h"
#include "expr/optypes.h"
#include "execution/SortState.h"

using namespace std::placeholders;

namespace taco {

Sort::Sort(std::unique_ptr<PlanNode>&& child,
           std::vector<std::unique_ptr<ExprNode>>&& sort_exprs,
           const std::vector<bool>& desc)
: PlanNode(TAG(Sort), std::move(child))
, m_cmp(std::bind(&Sort::sort_compare_func_impl, this, _1, _2))
, m_sort_exprs(std::move(sort_exprs))
, m_desc(desc)
{
    ASSERT(m_sort_exprs.size() == m_desc.size());
}

int
Sort::sort_compare_func_impl(const char *a, const char *b) const {
    // Get the child schema to deserialize records
    const Schema* schema = get_input_as<PlanNode>(0)->get_output_schema();
    
    // Deserialize both records
    std::vector<Datum> record_a_data = schema->DissemblePayload(a);
    std::vector<Datum> record_b_data = schema->DissemblePayload(b);
    
    // Convert to NullableDatumRef
    std::vector<NullableDatumRef> record_a;
    std::vector<NullableDatumRef> record_b;
    for (const auto& d : record_a_data) record_a.emplace_back(d);
    for (const auto& d : record_b_data) record_b.emplace_back(d);
    
    // Compare based on each sort expression in order
    for (size_t i = 0; i < m_sort_exprs.size(); ++i) {
        // Evaluate the sort expression on both records
        Datum val_a = m_sort_exprs[i]->Eval(record_a);
        Datum val_b = m_sort_exprs[i]->Eval(record_b);
        
        // Get the comparison function for this type
        auto typ = m_sort_exprs[i]->ReturnType();
        Oid cmp_func_id = g_catcache->FindOperator(OPTYPE_LT, typ->typid(), typ->typid());
        FunctionInfo cmp_func = FindBuiltinFunction(cmp_func_id);
        
        // Handle nulls: nulls are considered less than non-nulls
        bool a_null = val_a.isnull();
        bool b_null = val_b.isnull();
        
        if (a_null && b_null) {
            continue; // Both null, move to next sort key
        }
        if (a_null) {
            return m_desc[i] ? 1 : -1; // Nulls first in ASC, last in DESC
        }
        if (b_null) {
            return m_desc[i] ? -1 : 1;
        }
        
        // Use the comparison function to determine order
        // a < b returns true if a is less than b
        Datum a_lt_b = FunctionCall(cmp_func, val_a, val_b);
        Datum b_lt_a = FunctionCall(cmp_func, val_b, val_a);
        
        int cmp = 0;
        if (!a_lt_b.isnull() && a_lt_b.GetBool()) {
            cmp = -1; // a < b
        } else if (!b_lt_a.isnull() && b_lt_a.GetBool()) {
            cmp = 1; // a > b
        } else {
            cmp = 0; // a == b
        }
        
        if (cmp != 0) {
            // Apply descending flag
            return m_desc[i] ? -cmp : cmp;
        }
    }
    
    return 0; // All sort keys are equal
}

std::unique_ptr<Sort>
Sort::Create(std::unique_ptr<PlanNode>&& child,
             std::vector<std::unique_ptr<ExprNode>>&& sort_exprs,
             const std::vector<bool>& desc) {
    return absl::WrapUnique(
        new Sort(std::move(child), std::move(sort_exprs), desc));
}

Sort::~Sort() {
    // Cleanup handled automatically
}

void
Sort::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
Sort::create_exec_state() const {
    // Create the child execution state
    std::unique_ptr<PlanExecState> child_state = 
        get_input_as<PlanNode>(0)->create_exec_state();
    
    return absl::WrapUnique(new SortState(this, std::move(child_state)));
}

const Schema*
Sort::get_output_schema() const {
    // Sort doesn't change the schema
    return get_input_as<PlanNode>(0)->get_output_schema();
}


}