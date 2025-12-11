#ifndef EXECUTION_MERGEJOINSTATE_H
#define EXECUTION_MERGEJOINSTATE_H

#include "tdb.h"

#include "execution/PlanExecState.h"
#include "plan/MergeJoin.h"

namespace taco {

/*!
 * `MergeJoinState` is the execution state for merge joins. This execution
 * state should be able to iterate through all join results in ascending order
 * with respect to join keys.
 *
 * You will rely on `save_position` and `rewind(saved_position)` calls of its
 * children. Thus, you need to implement these functions for all executions
 * states (including `MergeJoinState`) except for `TableInsert` and `TableDelete`.
 *
 * CAUTION: You need to make sure the current record's `NullableDatumRef` that
 * the exeuction state pointing at is always memory safe until the operator is
 * closed.
 */
class MergeJoinState: public PlanExecState {
public:
    ~MergeJoinState() override;

    void node_properties_to_string(std::string &buf, int indent) const override;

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
    MergeJoinState(const MergeJoin* plan,
                   std::unique_ptr<PlanExecState>&& outer_state,
                   std::unique_ptr<PlanExecState>&& inner_state);

    const MergeJoin *m_plan;

    // Current records from outer and inner
    std::vector<NullableDatumRef> m_current_outer_record;
    std::vector<NullableDatumRef> m_current_inner_record;
    std::vector<NullableDatumRef> m_current_record;  // Combined record
    
    // State flags
    bool m_initialized;
    bool m_at_end;
    bool m_has_current_tuple;
    bool m_outer_has_tuple;
    bool m_inner_has_tuple;
    bool m_need_advance_for_next;  // True if we need to advance before finding next tuple
    
    // Saved position for rewinding inner to start of matching group
    Datum m_inner_group_start_position;
    bool m_in_inner_group;  // True if currently iterating over inner group
    std::vector<Datum> m_group_key_values;  // The key values of the current matching group
    
    // Helper functions
    int compare_join_keys() const;  // Compare outer and inner join keys
    bool advance_outer();
    bool advance_inner();
    void concatenate_records();

    friend class MergeJoin;
};

}   // namespace taco

#endif  // EXECUTION_MERGEJOINSTATE_H
