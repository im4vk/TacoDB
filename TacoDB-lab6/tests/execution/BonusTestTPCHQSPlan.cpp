#include "execution/BonusTestTPCHQS.h"

#include "catalog/aggtyp.h"
#include "plan/Selection.h"
#include "plan/CartesianProduct.h"
#include "plan/Projection.h"
#include "plan/Sort.h"
#include "plan/Limit.h"
#include "plan/Aggregation.h"
#include "plan/MergeJoin.h"
#include "plan/IndexNestedLoop.h"
#include "expr/AndOperator.h"
#include "expr/BinaryOperator.h"
#include "expr/Variable.h"
#include "expr/Literal.h"

namespace taco {

std::unique_ptr<PlanNode>
BonusTestTPCHQS::GetPlan() {
    auto param = GetParam();

    // QS (non-benchmark query): find the total difference of the value of
    // returned line itmes that may have been replaced by another line item
    // that was shipped to the same customer within a time window around the
    // receipt of the returned item.
    //
    // order 9 fields lineitem 16 fields
    // in total 50 fields after join.
    //
    // SELECT SUM(l1.l_extendedprice * (1 - l1.l_discount) -
    //            l2.l_extendedprice * (1 - l2.l_discount)), COUNT(*)
    // FROM lineitem l1, orders o1, lineitem l2, orders o2
    // WHERE l1.l_orderkey = o1.o_orderkey
    // AND l2_l_orderkey = o2.o_orderkey
    // AND l1.l_receiptdate > l2.l_shipdate
    // AND l1.l_receiptdate < l2.l_shipdate + interval [INTERVAL] day
    // AND o1.o_custkey = o2.o_custkey
    // and l1.l_returnflag = 'R'
    // and l2.l_returnflag <> 'R'
    //
    // Baseline Query Plan:
    // Aggregation_{SUM(l1.l_extendedprice * (1 - l1.l_discount) -
    //                  l2.l_extendedprice * (1 - l2.l_discount)), COUNT(1)} (
    //   Selection_{l1.l_orderkey = o1.o_orderkey
    //              AND l2_l_orderkey = o2.o_orderkey
    //              AND l1.l_receiptdate > l2.l_shipdate
    //              AND l1.l_receiptdate < l2.l_shipdate + interval [INTERVAL] day
    //              AND o1.o_custkey = o2.o_custkey
    //              AND l1.l_returnflag = 'R'
    //              AND l2.l_returnflag <> 'R'} (
    //     CartesianProduct(
    //       CartesianProduct(
    //         CartesianProduct(TableScan(lineitem), TableScan(order)),
    //         TableScan(lineitem)),
    //       TableScan(order))
    //   )
    // )
    //

    // Optimized Query Plan:
    // Strategy: Filter early, use indexes for joins
    // Join order: l1 (filtered) → o1 → o2 → l2 (filtered)
    
    // Step 1: Filter l1 by l_returnflag = 'R'
    P ts_l1 = TableScan::Create(m_lineitem);
    E sc_lr1 = SelPred(ts_l1->get_output_schema(), "l_returnflag", OPTYPE(EQ), "R");
    P s_l1 = Selection::Create(std::move(ts_l1), std::move(sc_lr1));

    // Step 2: Join l1 → o1 using idx_o_orderkey
    std::vector<E> join_exprs_o1;
    join_exprs_o1.emplace_back(FieldRef(s_l1->get_output_schema(), "l_orderkey"));
    P inl_l1o1 = IndexNestedLoop::Create(
        std::move(s_l1),
        m_idx_o_orderkey,
        std::move(join_exprs_o1),
        nullptr, false, false
    );

    // Step 3: Join (l1-o1) → o2 using idx_o_custkey (same customer)
    std::vector<E> join_exprs_o2;
    join_exprs_o2.emplace_back(FieldRef(inl_l1o1->get_output_schema(), "o_custkey"));
    P inl_l1o1o2 = IndexNestedLoop::Create(
        std::move(inl_l1o1),
        m_idx_o_custkey,
        std::move(join_exprs_o2),
        nullptr, false, false
    );

    // Step 4: Join (l1-o1-o2) → l2 using idx_l_orderkey_l_linenumber
    std::vector<E> join_exprs_l2;
    // Field ID after l1(16) + o1(9) = 25 fields, o2.o_orderkey is at position 25
    join_exprs_l2.emplace_back(Variable::Create(inl_l1o1o2->get_output_schema(), 25));
    P inl_l1o1o2l2 = IndexNestedLoop::Create(
        std::move(inl_l1o1o2),
        m_idx_l_orderkey_l_linenumber,
        std::move(join_exprs_l2),
        nullptr, false, false
    );

    // Step 5: Filter l2.l_returnflag <> 'R' and band join conditions
    // Field IDs after l1(16) + o1(9) + o2(9) + l2(16) = 50 fields
    // l1.l_receiptdate -> 12
    // l2.l_shipdate -> 25+9+10 = 44
    // l2.l_returnflag -> 25+9+8 = 42
    E sc_lr2 = SelPred(inl_l1o1o2l2->get_output_schema(), 42, OPTYPE(NE), "R");
    E jp_band1 = JoinPred(inl_l1o1o2l2->get_output_schema(), 12, OPTYPE(GT), 44);
    std::unique_ptr<ExprNode> new_date = BinaryOperator::Create(OPTYPE(ADD),
        Variable::Create(inl_l1o1o2l2->get_output_schema(), 44),
        Literal::Create(Datum::From(param), initoids::TYP_INT4));
    E jp_band2 = BinaryOperator::Create(OPTYPE(LT),
        Variable::Create(inl_l1o1o2l2->get_output_schema(), 12), std::move(new_date));
    
    E s_cond1 = AndOperator::Create(std::move(sc_lr2), std::move(jp_band1));
    E s_cond = AndOperator::Create(std::move(s_cond1), std::move(jp_band2));
    P c_lolo = std::move(inl_l1o1o2l2);

    // Note: Field ID map after joining in l1, o1, o2, l2 order:
    // l1.l_orderkey field -> 0
    // l1.l_receiptdate -> 12
    // l1.l_returnflag -> 8
    // l1.l_extendedprice -> 5
    // l1.l_discount -> 6
    // o1 starts at 16 (9 fields)
    // o1.o_orderkey field -> 16
    // o1.o_custkey field -> 17
    // o2 starts at 25 (9 fields)
    // o2.o_orderkey field -> 25
    // o2.o_custkey field -> 26
    // l2 starts at 34 (16 fields)
    // l2.l_orderkey field -> 34
    // l2.l_shipdate -> 44
    // l2.l_returnflag -> 42
    // l2.l_extendedprice -> 39
    // l2.l_discount -> 40

    P sel = Selection::Create(std::move(c_lolo), std::move(s_cond));
    std::vector<E> agg_exprs;
    E l1_revpct = BinaryOperator::Create(OPTYPE(SUB),
        Literal::Create(Datum::From((double) 1.0), initoids::TYP_DOUBLE),
        Variable::Create(sel->get_output_schema(), 6));
    E l1_rev = BinaryOperator::Create(OPTYPE(MUL),
        Variable::Create(sel->get_output_schema(), 5),
        std::move(l1_revpct));
    E l2_revpct = BinaryOperator::Create(OPTYPE(SUB),
        Literal::Create(Datum::From((double) 1.0), initoids::TYP_DOUBLE),
        Variable::Create(sel->get_output_schema(), 40));
    E l2_rev = BinaryOperator::Create(OPTYPE(MUL),
        Variable::Create(sel->get_output_schema(), 39),
        std::move(l2_revpct));
    agg_exprs.emplace_back(BinaryOperator::Create(OPTYPE(SUB),
                                                  std::move(l1_rev),
                                                  std::move(l2_rev)));

    agg_exprs.emplace_back(Literal::Create(Datum::From((uint64_t)1),
                                           initoids::TYP_UINT8));

    P agg = Aggregation::Create(std::move(sel), std::move(agg_exprs),
                                { AGGTYPE(SUM), AGGTYPE(COUNT) });

    return agg;
}

}   // namespace taco

