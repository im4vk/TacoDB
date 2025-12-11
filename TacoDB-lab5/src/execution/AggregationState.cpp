#include "execution/AggregationState.h"
#include "utils/builtin_funcs.h"

namespace taco {

AggregationState::AggregationState(
    const Aggregation* plan,
    std::unique_ptr<PlanExecState>&& child)
: PlanExecState(TAG(AggregationState), std::move(child))
, m_plan(plan)
, m_result_returned(false)
{
    // Initialize accumulators for each aggregation
    m_accumulators.reserve(m_plan->m_exprs.size());
    for (size_t i = 0; i < m_plan->m_exprs.size(); ++i) {
        // Call the init function to get the initial accumulator value
        Datum init_result = FunctionCall(m_plan->m_init_funcs[i]);
        m_accumulators.emplace_back(std::move(init_result));
    }
}

AggregationState::~AggregationState() {
    // Cleanup handled automatically
}

void
AggregationState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

void
AggregationState::init() {
    // Initialize the child and reset state
    get_input_as<PlanExecState>(0)->init();
    m_result_returned = false;
    m_results.clear();
    m_result_refs.clear();
    
    // Re-initialize all accumulators
    m_accumulators.clear();
    for (size_t i = 0; i < m_plan->m_exprs.size(); ++i) {
        Datum init_result = FunctionCall(m_plan->m_init_funcs[i]);
        m_accumulators.emplace_back(std::move(init_result));
    }
}

bool
AggregationState::next_tuple() {
    // Aggregation returns exactly one tuple
    if (m_result_returned) {
        return false;
    }
    
    // Accumulate all child records
    PlanExecState* child = get_input_as<PlanExecState>(0);
    while (child->next_tuple()) {
        std::vector<NullableDatumRef> child_record = child->get_record();
        
        // For each aggregation, evaluate the expression and accumulate
        for (size_t i = 0; i < m_plan->m_exprs.size(); ++i) {
            // Evaluate the expression on the current record
            Datum expr_result = m_plan->m_exprs[i]->Eval(child_record);
            
            // Call the accumulate function
            // NOTE: Accumulate functions modify the accumulator IN PLACE and return VOID (null)
            // So we pass the accumulator and it gets modified, but don't update it with the return value
            FunctionCall(m_plan->m_accum_funcs[i],
                        m_accumulators[i],
                        expr_result);
        }
    }
    
    // Finalize all aggregations
    m_results.clear();
    m_results.reserve(m_plan->m_exprs.size());
    for (size_t i = 0; i < m_plan->m_exprs.size(); ++i) {
        Datum final_result = FunctionCall(m_plan->m_final_funcs[i],
                                          m_accumulators[i]);
        m_results.emplace_back(std::move(final_result));
    }
    
    // Convert to NullableDatumRef for output
    m_result_refs.clear();
    m_result_refs.reserve(m_results.size());
    for (const Datum& datum : m_results) {
        m_result_refs.emplace_back(datum);
    }
    
    m_result_returned = true;
    return true;
}

std::vector<NullableDatumRef>
AggregationState::get_record() {
    // Return the aggregation results
    return m_result_refs;
}

void
AggregationState::close() {
    // Close the child execution state
    get_input_as<PlanExecState>(0)->close();
    m_result_returned = false;
    m_results.clear();
    m_result_refs.clear();
    m_accumulators.clear();
}

void
AggregationState::rewind() {
    // Rewind means we need to re-compute the aggregation
    init();
}

Datum
AggregationState::save_position() const {
    // Save whether we've returned the result
    // If we've already computed results, they are stable (aggregation produces one row)
    // so we don't need to save the actual result data - it's already in m_results
    return Datum::From(m_result_returned);
}

bool
AggregationState::rewind(DatumRef saved_position) {
    // Restore the result_returned flag
    // The results (if already computed) are still in m_results and m_result_refs
    // so we don't need to recompute them
    m_result_returned = saved_position.GetBool();
    
    // If we're rewinding to before the result was returned,
    // we need to reset and recompute
    if (!m_result_returned) {
        // Reset to initial state
        init();
    }
    // Otherwise, the results are already computed and cached in m_results/m_result_refs
    
    return true;
}



}