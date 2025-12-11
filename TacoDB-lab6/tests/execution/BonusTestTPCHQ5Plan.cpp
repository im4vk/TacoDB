#include "execution/BonusTestTPCHQ5.h"

#include "tdb.h"
#include "utils/builtin_funcs.h"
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
#include "expr/Literal.h"

namespace taco {

std::unique_ptr<PlanNode>
BonusTestTPCHQ5::GetPlan() {
    auto param = GetParam();

    // Q5: Total revenue from local suppliers within a region and date range
    //
    // SELECT SUM(l_extendedprice * (1 - l_discount)), COUNT(*)
    // FROM customer, orders, lineitem, supplier, nation, region
    // WHERE c_custkey = o_custkey AND l_orderkey = o_orderkey
    // AND l_suppkey = s_suppkey AND c_nationkey = s_nationkey
    // AND s_nationkey = n_nationkey AND n_regionkey = r_regionkey
    // AND r_name = '[REGION]'
    // AND o_orderdate >= date '[DATE]'
    // AND o_orderdate < date '[DATE]' + interval '365' day;
    //
    // Optimized strategy:
    // 1. Filter region (1 row) → CartesianProduct with nation (5 rows)
    // 2. For customer-order join: use idx_o_custkey (orders indexed by custkey)
    // 3. For order-lineitem join: use idx_l_orderkey_l_linenumber
    // 4. Filter remaining predicates at the end
    //
    // Available indexes:
    // - idx_o_custkey on orders(o_custkey) ✓
    // - idx_l_orderkey_l_linenumber on lineitem(l_orderkey, l_linenumber) ✓
    // - NO indexes on s_nationkey, c_nationkey, n_regionkey
    //
    // Plan: region → nation → supplier → (filter nation) → 
    //       customer → orders (via idx) → lineitem (via idx) → 
    //       filter (l_suppkey, c_nationkey, dates)

    // Step 1: Filter region by r_name (1 row)
    P ts_r = TableScan::Create(m_region);
    E sc_r = SelPred(ts_r->get_output_schema(), "r_name", OPTYPE(EQ), param.first);
    P s_r = Selection::Create(std::move(ts_r), std::move(sc_r));

    // Step 2: Join region → nation (CartesianProduct + filter since nation is small ~25 rows)
    P ts_n = TableScan::Create(m_nation);
    P c_rn = CartesianProduct::Create(std::move(s_r), std::move(ts_n));
    E jp_rn = JoinPred(c_rn->get_output_schema(), "r_regionkey", OPTYPE(EQ), "n_regionkey");
    P s_rn = Selection::Create(std::move(c_rn), std::move(jp_rn));

    // Step 3: Join (region-nation) → supplier (CartesianProduct + filter on s_nationkey = n_nationkey)
    // Supplier is ~10K rows, nation-region is ~5 rows, so this produces ~50K intermediate rows
    P ts_s = TableScan::Create(m_supplier);
    P c_rns = CartesianProduct::Create(std::move(s_rn), std::move(ts_s));
    E jp_ns = JoinPred(c_rns->get_output_schema(), "n_nationkey", OPTYPE(EQ), "s_nationkey");
    P s_rns = Selection::Create(std::move(c_rns), std::move(jp_ns));

    // Step 4: Join → customer (CartesianProduct + filter on c_nationkey = s_nationkey)
    // We need to get customers in the same nation as the supplier
    P ts_c = TableScan::Create(m_customer);
    P c_rnsc = CartesianProduct::Create(std::move(s_rns), std::move(ts_c));
    E jp_sc = JoinPred(c_rnsc->get_output_schema(), "s_nationkey", OPTYPE(EQ), "c_nationkey");
    P s_rnsc = Selection::Create(std::move(c_rnsc), std::move(jp_sc));

    // Step 5: Join → orders using idx_o_custkey (efficient!)
    std::vector<E> join_exprs_o;
    join_exprs_o.emplace_back(FieldRef(s_rnsc->get_output_schema(), "c_custkey"));
    P inl_rnsco = IndexNestedLoop::Create(
        std::move(s_rnsc),
        m_idx_o_custkey,
        std::move(join_exprs_o),
        nullptr, false, false
    );

    // Step 6: Filter orders by o_orderdate range
    auto dateinfunc = m_typid2infunc.at(initoids::TYP_DATE);
    Datum date_str = Datum::FromCString(param.second.c_str());
    Datum date = FunctionCallWithTypparam(dateinfunc, 0, date_str);
    
    E sc_o1 = SelPred(inl_rnsco->get_output_schema(), "o_orderdate", OPTYPE(GE), param.second);
    std::unique_ptr<ExprNode> new_date = BinaryOperator::Create(OPTYPE(ADD),
                Literal::Create(date.Copy(), initoids::TYP_DATE),
                Literal::Create(Datum::From(365), initoids::TYP_INT4));
    E sc_o2 = BinaryOperator::Create(OPTYPE(LT),
                                      FieldRef(inl_rnsco->get_output_schema(), "o_orderdate"),
                                      std::move(new_date));
    E s_o_pred = AndOperator::Create(std::move(sc_o1), std::move(sc_o2));
    P s_rnsco = Selection::Create(std::move(inl_rnsco), std::move(s_o_pred));

    // Step 7: Join → lineitem using idx_l_orderkey_l_linenumber (efficient!)
    std::vector<E> join_exprs_l;
    join_exprs_l.emplace_back(FieldRef(s_rnsco->get_output_schema(), "o_orderkey"));
    P inl_rnscol = IndexNestedLoop::Create(
        std::move(s_rnsco),
        m_idx_l_orderkey_l_linenumber,
        std::move(join_exprs_l),
        nullptr, false, false
    );

    // Step 8: Filter l_suppkey = s_suppkey
    E jp_ls = JoinPred(inl_rnscol->get_output_schema(), "l_suppkey", OPTYPE(EQ), "s_suppkey");
    P sel = Selection::Create(std::move(inl_rnscol), std::move(jp_ls));

    // Step 9: Aggregation
    std::vector<E> agg_exprs;
    E a_discount = BinaryOperator::Create(OPTYPE(SUB),
        Literal::Create(Datum::From((double)1.0), initoids::TYP_DOUBLE),
        FieldRef(sel->get_output_schema(), "l_discount"));
    agg_exprs.emplace_back(BinaryOperator::Create(OPTYPE(MUL),
        FieldRef(sel->get_output_schema(), "l_extendedprice"),
        std::move(a_discount)));

    agg_exprs.emplace_back(Literal::Create(Datum::From(1), initoids::TYP_INT4));

    P agg = Aggregation::Create(std::move(sel),
                                std::move(agg_exprs),
                                { AGGTYPE(SUM), AGGTYPE(COUNT) });

    return agg;
}

}   // namespace taco
