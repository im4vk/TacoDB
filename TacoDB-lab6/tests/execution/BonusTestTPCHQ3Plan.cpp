#include "execution/BonusTestTPCHQ3.h"

#include "plan/Selection.h"
#include "plan/CartesianProduct.h"
#include "plan/MergeJoin.h"
#include "plan/IndexNestedLoop.h"
#include "plan/Projection.h"
#include "plan/Sort.h"
#include "plan/Limit.h"
#include "expr/AndOperator.h"

namespace taco {

std::unique_ptr<PlanNode>
BonusTestTPCHQ3::GetPlan() {
    // parameter: SEGMENT, DATE
    auto param = GetParam();

    // Q3 (adaptation from benchmark query Q3): find top 100 unfulfilled orders
    // ealier than [DATE] for [SEGMENT]'s customers with highest ship priority,
    // highest total price and ealiest date.
    //
    // [SEGMENT] will be replaced with the test parameter as a literal
    // [DATE] will be replaced with the test parameter as a literal
    //
    // SELECT o_orderkey, o_orderdate, o_totalprice, o_shippriority
    // FROM customer, orders
    // WHERE c_mktsegment = '[SEGMENT]'
    // AND c_custkey = o_custkey
    // AND o_orderdate < date '[DATE]'
    // AND o_orderstatus <> 'F'
    // ORDER BY o_shippriority DESC, o_totalprice DESC, o_orderdate ASC
    // LIMIT 100;
    //
    // Baseline Query Plan:
    // Limit_{100}(
    //   Sort_{o_shippriority DESC, o_totalprice DESC, o_orderdate ASC} (
    //     Projection_{o_orderkey, o_orderdate, o_totalprice, o_shippriority} (
    //       Selection_{c_mktsegment = '[SEGMENT]' AND c_custkey = o_custkey
    //                  AND o_orderdate < date '[DATE]' AND o_orderstatus <> 'F'} (
    //         CartesianProduct_{TableScan_{customer}, TableScan_{orders}}
    //       )
    //     )
    //   )
    // )


    // Optimized Query Plan:
    // 1. Push down customer selection (c_mktsegment filter)
    // 2. Use IndexNestedLoop with idx_o_custkey to join customer → orders
    // 3. Filter orders (o_orderdate, o_orderstatus) after join
    // 4. Project, Sort, Limit as before

    // Step 1: Filter customer by c_mktsegment
    P ts_c = TableScan::Create(m_customer);
    E s_c_pred = SelPred(ts_c->get_output_schema(), "c_mktsegment",
                         OPTYPE(EQ), param.first);
    P s_c = Selection::Create(std::move(ts_c), std::move(s_c_pred));

    // Step 2: IndexNestedLoop join using idx_o_custkey
    // Join outer (filtered customer) with inner (orders via idx_o_custkey)
    std::vector<E> join_exprs_outer;
    join_exprs_outer.emplace_back(FieldRef(s_c->get_output_schema(), "c_custkey"));
    
    P inl_co = IndexNestedLoop::Create(
        std::move(s_c),
        m_idx_o_custkey,
        std::move(join_exprs_outer),
        nullptr,  // upper_expr (same as lower for equi-join)
        false,    // lower_isstrict
        false     // upper_isstrict
    );

    // Step 3: Filter orders by o_orderdate and o_orderstatus
    E s_o_pred_1 = SelPred(inl_co->get_output_schema(), "o_orderstatus",
                           OPTYPE(NE), "F");
    E s_o_pred_2 = SelPred(inl_co->get_output_schema(), "o_orderdate",
                          OPTYPE(LT), param.second);
    E s_o_pred = AndOperator::Create(std::move(s_o_pred_1), std::move(s_o_pred_2));
    P s_co = Selection::Create(std::move(inl_co), std::move(s_o_pred));

    // Step 4: Project, Sort, Limit
    std::vector<E> p_co_list;
    p_co_list.emplace_back(FieldRef(s_co->get_output_schema(), "o_orderkey"));
    p_co_list.emplace_back(FieldRef(s_co->get_output_schema(), "o_orderdate"));
    p_co_list.emplace_back(FieldRef(s_co->get_output_schema(), "o_totalprice"));
    p_co_list.emplace_back(FieldRef(s_co->get_output_schema(), "o_shippriority"));
    P p_co = Projection::Create(std::move(s_co), std::move(p_co_list));
    
    std::vector<E> sort_co_list;
    sort_co_list.emplace_back(Variable::Create(p_co->get_output_schema(), 3));  // o_shippriority DESC
    sort_co_list.emplace_back(Variable::Create(p_co->get_output_schema(), 2));  // o_totalprice DESC
    sort_co_list.emplace_back(Variable::Create(p_co->get_output_schema(), 1));  // o_orderdate ASC
    // Sort directions: false = DESC, true = ASC
    P sort_nc = Sort::Create(std::move(p_co), std::move(sort_co_list),
                             { false, false, true });
    P limit_nc = Limit::Create(std::move(sort_nc), 100);

    return limit_nc;
}

}   // namespace taco

