#include "catalog/CatCache.h"
#include "plan/Aggregation.h"
#include "execution/AggregationState.h"
#include "utils/builtin_funcs.h"

namespace taco {

Aggregation::Aggregation(std::unique_ptr<PlanNode>&& child,
                         std::vector<std::unique_ptr<ExprNode>>&& exprs,
                         const std::vector<AggType>& aggtyps)
: PlanNode(TAG(Aggregation), std::move(child))
, m_exprs(std::move(exprs))
, m_aggtyps(aggtyps)
{
    // Lookup aggregation functions for each expression
    ASSERT(m_exprs.size() == m_aggtyps.size());
    
    std::vector<Oid> output_typids;
    std::vector<uint64_t> output_typparams;
    std::vector<bool> output_isnullables;
    
    for (size_t i = 0; i < m_exprs.size(); ++i) {
        // Get the expression's return type
        Oid expr_typid = m_exprs[i]->ReturnType()->typid();
        
        // Find the aggregation for this type and operation
        Oid agg_id = g_catcache->FindAggregationByTidAndOprType(m_aggtyps[i], expr_typid);
        m_agg_ids.push_back(agg_id);
        
        // Get the aggregation info
        auto agg_info = g_catcache->FindAggregation(agg_id);
        ASSERT(agg_info != nullptr);
        
        // Look up the init, accumulate, and finalize functions
        m_init_funcs.push_back(FindBuiltinFunction(agg_info->agginitfuncid()));
        m_accum_funcs.push_back(FindBuiltinFunction(agg_info->aggaccfuncid()));
        m_final_funcs.push_back(FindBuiltinFunction(agg_info->aggfinalizefuncid()));
        
        // The output type is the finalize function's return type
        auto final_func = g_catcache->FindFunction(agg_info->aggfinalizefuncid());
        output_typids.push_back(final_func->funcrettypid());
        output_typparams.push_back(0); // Default type param
        output_isnullables.push_back(true); // Aggregations can return null
    }
    
    // Create the output schema
    m_schema.reset(Schema::Create(output_typids, output_typparams, output_isnullables));
    m_schema->ComputeLayout();
}

Aggregation::~Aggregation() {
    // Cleanup handled automatically
}

std::unique_ptr<Aggregation>
Aggregation::Create(std::unique_ptr<PlanNode>&& child,
                    std::vector<std::unique_ptr<ExprNode>>&& exprs,
                    const std::vector<AggType>& aggtyp) {
    return absl::WrapUnique(
        new Aggregation(std::move(child), std::move(exprs), aggtyp));
}

void
Aggregation::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
Aggregation::create_exec_state() const {
    // Create the child execution state
    std::unique_ptr<PlanExecState> child_state = 
        get_input_as<PlanNode>(0)->create_exec_state();
    
    return absl::WrapUnique(new AggregationState(this, std::move(child_state)));
}

const Schema*
Aggregation::get_output_schema() const {
    return m_schema.get();
}

};