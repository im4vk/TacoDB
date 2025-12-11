#ifndef EXECUTION_CARTESIANPRODUCTSTATE_H
#define EXECUTION_CARTESIANPRODUCTSTATE_H

#include "execution/PlanExecState.h"
#include "plan/CartesianProduct.h"
#include "base/tdb_base.h"

#ifdef PR_JOIN_SOL
#define BNL
#endif

namespace taco {

/*!
 * `CartesianProductState` is the execution state for cartesian product. This
 * execution state should iterate through all `n * m` output records once.
 *
 * Special note: please implement the block nested loop algorithm with an outer
 * block size of **2** pages.
 *
 * CAUTION: You need to make sure the current record's `NullableDatumRef` that
 * the exeuction state pointing at is always memory safe until the operator is
 * closed
 */
class CartesianProductState: public PlanExecState {
public:
    ~CartesianProductState() override;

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
    CartesianProductState(const CartesianProduct *plan,
                          std::unique_ptr<PlanExecState>&& left,
                          std::unique_ptr<PlanExecState>&& right);

    void load_next_outer_block();

    const CartesianProduct* m_plan;

    // You can add your own states here.
    // Block nested loop state
    std::vector<std::vector<Datum>> m_outer_block_storage;      // Owned copies of outer tuples
    std::vector<std::vector<NullableDatumRef>> m_outer_block;   // References into storage for quick access
    size_t m_outer_block_idx;  // Index within current outer block
    size_t m_global_outer_idx;  // Global index of current outer tuple (total seen from start)
    std::vector<NullableDatumRef> m_current_record;  // Current output record
    bool m_at_end;  // Whether we've reached the end
    bool m_has_current_tuple;  // Whether we have a valid current tuple (after successful next_tuple)
    bool m_inner_has_tuple;  // Whether inner child has a valid tuple (for BNL)

    std::vector<bool> m_outer_pass_by_ref;  // Pass-by-ref flags for the outer schema
    unique_malloced_ptr m_outer_block_varlen_buffer;  // backing storage for varlen copies
    size_t m_outer_block_varlen_capacity = 0;  // bytes allocated in varlen buffer
    size_t m_outer_block_varlen_used = 0;  // bytes currently used in varlen buffer

    friend class CartesianProduct;
};

}    // namespace taco

#endif