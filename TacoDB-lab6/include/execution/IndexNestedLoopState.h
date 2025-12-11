#ifndef EXECUTION_INDEXNESTEDLOOPSTATE_H
#define EXECUTION_INDEXNESTEDLOOPSTATE_H

#include "tdb.h"

#include "storage/Table.h"
#include "catalog/Schema.h"
#include "index/Index.h"
#include "index/IndexKey.h"
#include "plan/IndexNestedLoop.h"
#include "execution/PlanExecState.h"

namespace taco {

/*!
 * `IndexNestedLoopState` is the execution state for merge joins. This
 * execution state should be able to iterate through all join results.
 * You don't need to guarantee any order for iteration.
 *
 * CAUTION: You need to make sure the current record's `NullableDatumRef` that
 * the exeuction state pointing at is always memory safe until the operator is
 * closed.
 */
class IndexNestedLoopState: public PlanExecState {
public:
    ~IndexNestedLoopState() override;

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
    IndexNestedLoopState(const IndexNestedLoop* plan,
                        std::unique_ptr<PlanExecState>&& outer_state);

    const IndexNestedLoop *m_plan;
    
    // Inner table and index
    std::unique_ptr<Index> m_inner_idx;
    std::unique_ptr<Index::Iterator> m_inner_iter;
    std::unique_ptr<Table> m_inner_table;
    const Schema *m_inner_table_schema;
    const Schema *m_index_key_schema;

    // Current records
    std::vector<NullableDatumRef> m_current_outer_record;
    std::vector<Datum> m_current_inner_data;
    std::vector<NullableDatumRef> m_current_record;

    // Active search keys must stay alive for the iterator lifetime
    UniqueIndexKey m_active_lower_key;
    UniqueIndexKey m_active_upper_key;
    std::vector<Datum> m_key_data_buffer;

    // State flags
    bool m_initialized;
    bool m_at_end;
    bool m_has_current_tuple;
    bool m_outer_has_tuple;

    void ResetInnerIterator();
    void PrepareKeyStorage(size_t num_keys_needed);

    friend class IndexNestedLoop;
};

}   // namespace taco


#endif      // EXECUTION_INDEXNESTEDLOOPSTATE_H
