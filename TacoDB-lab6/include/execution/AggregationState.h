#ifndef EXECUTION_AGGREGATION_H
#define EXECUTION_AGGREGATION_H

#include "execution/PlanExecState.h"
#include "plan/Aggregation.h"

namespace taco {

/*!
 * `AggregationState` is the execution state for aggregation. This execution
 * state should always return one and only one record which is the aggregation
 * result.
 *
 * CAUTION: You need to make sure the aggregation result Datum is memory safe
 * until the operator is closed.
 */
class AggregationState: public PlanExecState {
public:
    ~AggregationState() override;

    void node_properties_to_string(std::string& buf, int indent) const override;

    void init() override;

    bool next_tuple() override;

    std::vector<NullableDatumRef> get_record() override;

    void close() override;

    void rewind() override;

    Datum save_position() const override;

    bool rewind(DatumRef saved_position) override;

    const PlanNode*
    get_plan() const override {
        return m_plan;
    }

private:
    AggregationState(const Aggregation* scan,
                     std::unique_ptr<PlanExecState>&& child);

    const Aggregation* m_plan;
    
    // Accumulator values for each aggregation
    std::vector<Datum> m_accumulators;
    
    // Final aggregation results
    std::vector<Datum> m_results;
    std::vector<NullableDatumRef> m_result_refs;
    
    // Track whether we've computed and returned the result
    bool m_result_returned;

    friend class Aggregation;
};

}    // namespace taco

#endif
