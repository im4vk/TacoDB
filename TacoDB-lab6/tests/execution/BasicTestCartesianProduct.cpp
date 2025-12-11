#include "base/TDBDBTest.h"

#include "catalog/Schema.h"
#include "plan/TempTable.h"
#include "plan/CartesianProduct.h"
#include "execution/CartesianProductState.h"

namespace taco {

static constexpr uint32_t s_reorder_mask = 0xf73cda37u;
static const char *s_f1 = "f1";
static const char *s_f2 = "f2";

class BasicTestCartesianProduct: public TDBDBTest {
protected:
    std::unique_ptr<TempTable>
    CreateTempTable(uint32_t n, Oid typid, absl::string_view field_name) {
        auto schema = Schema::Create({typid}, {0}, {false},
                                     {cast_as_string(field_name)});
        std::unique_ptr<TempTable> plan = TempTable::Create(schema);
        for (size_t i = 0; i < n; ++i) {
            std::vector<Datum> rec;
            rec.emplace_back(Datum::From((uint64_t)(i ^ s_reorder_mask)));
            plan->insert_record(std::move(rec));
        }
        return plan;
    }
};

TEST_F(BasicTestCartesianProduct, TestManyToOne) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 10;
    const uint32_t n2 = 1;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<bool> found;
    size_t round = 0;
    for (uint32_t rewind_pos : { (uint32_t) 0, (uint32_t) 1,
                                 n / 5, n - 1, n, n}) {
        found.clear();
        found.resize(n, false);
        uint32_t nfound = 0;
        for (uint32_t i = 0; i < rewind_pos; ++i) {
            ASSERT_TRUE(s->next_tuple()) << round;
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            uint32_t k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            uint32_t k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            uint32_t k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;
            ++nfound;
        }

        if (rewind_pos == n) {
            ASSERT_FALSE(s->next_tuple());
            ASSERT_FALSE(s->next_tuple());
        }
        ASSERT_EQ(nfound, rewind_pos);
        s->rewind();
        ++round;
    }
    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestOneToMany) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 1;
    const uint32_t n2 = 10;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<bool> found;
    size_t round = 0;
    for (uint32_t rewind_pos : { (uint32_t) 0, (uint32_t) 1,
                                 n / 5, n - 1, n, n}) {
        found.clear();
        found.resize(n, false);
        uint32_t nfound = 0;
        for (uint32_t i = 0; i < rewind_pos; ++i) {
            ASSERT_TRUE(s->next_tuple()) << round;
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            uint32_t k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            uint32_t k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            uint32_t k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;
            ++nfound;
        }

        if (rewind_pos == n) {
            ASSERT_FALSE(s->next_tuple());
            ASSERT_FALSE(s->next_tuple());
        }
        ASSERT_EQ(nfound, rewind_pos);
        s->rewind();
        ++round;
    }
    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestManyToMany) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 10;
    const uint32_t n2 = 10;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<bool> found;
    size_t round = 0;
    for (uint32_t rewind_pos : { (uint32_t) 0, (uint32_t) 1,
                                 n / 5, n - 1, n, n}) {
        found.clear();
        found.resize(n, false);
        uint32_t nfound = 0;
        for (uint32_t i = 0; i < rewind_pos; ++i) {
            ASSERT_TRUE(s->next_tuple()) << round;
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            uint32_t k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            uint32_t k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            uint32_t k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;
            ++nfound;
        }

        if (rewind_pos == n) {
            ASSERT_FALSE(s->next_tuple());
            ASSERT_FALSE(s->next_tuple());
        }
        ASSERT_EQ(nfound, rewind_pos);
        s->rewind();
        ++round;
    }
    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestEmptyResult) {
    TDB_TEST_BEGIN

    uint32_t n1 = 0;
    uint32_t n2 = 10;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));
    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->rewind();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->close();

    n1 = 10;
    n2 = 0;
    p1 = CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    p2 = CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    p3 = CartesianProduct::Create(std::move(p1), std::move(p2));

    s = p3->create_exec_state();
    s->init();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->rewind();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->close();

    n1 = 0;
    n2 = 0;
    p1 = CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    p2 = CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    p3 = CartesianProduct::Create(std::move(p1), std::move(p2));

    s = p3->create_exec_state();
    s->init();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->rewind();
    ASSERT_FALSE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());
    s->close();

    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestRewindPriorToFirstTuple) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 1;
    const uint32_t n2 = 3;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    Datum saved_pos = s->save_position();

    ASSERT_TRUE(s->next_tuple());
    std::vector<NullableDatumRef> rec = s->get_record();
    ASSERT_EQ(rec.size(), 2);
    uint32_t k1 = rec[0].GetUInt32() ^ s_reorder_mask;
    ASSERT_GE(k1, 0);
    ASSERT_LT(k1, n1);

    uint64_t k2 = rec[1].GetUInt64() ^ s_reorder_mask;
    ASSERT_GE(k2, 0);
    ASSERT_LT(k2, n2);

    ASSERT_TRUE(s->next_tuple());
    rec = s->get_record();
    ASSERT_EQ(rec.size(), 2);
    uint32_t k12 = rec[0].GetUInt32() ^ s_reorder_mask;
    ASSERT_EQ(k1, k12);

    uint64_t k22 = rec[1].GetUInt64() ^ s_reorder_mask;
    ASSERT_NE(k2, k22);

    /*
     * Rewind back prior to the first tuple, so next call will return the first
     * tuple again.
     */
    ASSERT_FALSE(s->rewind(saved_pos));
    ASSERT_TRUE(s->next_tuple());
    rec = s->get_record();
    ASSERT_EQ(rec.size(), 2);
    uint32_t k1_ = rec[0].GetUInt32() ^ s_reorder_mask;
    uint64_t k2_ = rec[1].GetUInt64() ^ s_reorder_mask;
    EXPECT_EQ(k1_, k1);
    EXPECT_EQ(k2_, k2);

    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestRewindAfterLastTuple) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 1;
    const uint32_t n2 = 3;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    ASSERT_TRUE(s->next_tuple());
    std::vector<NullableDatumRef> rec = s->get_record();
    ASSERT_EQ(rec.size(), 2);
    uint32_t k1 = rec[0].GetUInt32() ^ s_reorder_mask;
    ASSERT_GE(k1, 0);
    ASSERT_LT(k1, n1);

    uint64_t k2 = rec[1].GetUInt64() ^ s_reorder_mask;
    ASSERT_GE(k2, 0);
    ASSERT_LT(k2, n2);

    ASSERT_TRUE(s->next_tuple());
    rec = s->get_record();
    ASSERT_EQ(rec.size(), 2);
    uint32_t k12 = rec[0].GetUInt32() ^ s_reorder_mask;
    ASSERT_EQ(k1, k12);

    uint64_t k22 = rec[1].GetUInt64() ^ s_reorder_mask;
    ASSERT_NE(k2, k22);

    ASSERT_TRUE(s->next_tuple());
    ASSERT_FALSE(s->next_tuple());

    Datum saved_pos = s->save_position();

    ASSERT_NO_ERROR(s->rewind());
    ASSERT_TRUE(s->next_tuple());

    /*
     * Rewind to after the last tuple, so next call to next_tuple() will return
     * false.
     */
    ASSERT_FALSE(s->rewind(saved_pos));
    ASSERT_FALSE(s->next_tuple());

    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestRewindToMiddle1) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 3000;
    const uint32_t n2 = 10;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<Datum> saved_positions;
    std::vector<uint32_t> expected_k;
    std::vector<uint32_t> expected_next_k;
    std::vector<bool> found;
    found.clear();
    found.resize(n, false);
    uint32_t i = 0;
    for (uint32_t rewind_pos : { (uint32_t) n2 / 2,
                                 (uint32_t) n2,
                                 (uint32_t) n1,
                                 (uint32_t) n / 2,
                                 (uint32_t) n / 2 + n2 / 2,
                                 (uint32_t) n / 2 + n2,
                                 n - 1, n}) {
        uint32_t k1;
        uint32_t k2;
        uint32_t k;
        while (i < rewind_pos) {
            ASSERT_TRUE(s->next_tuple());
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;

            if (expected_next_k.size() < expected_k.size()) {
                expected_next_k.push_back(k);
            }
            ++i;
        }

        saved_positions.emplace_back(s->save_position());
        expected_k.push_back(k);
    }

    ASSERT_FALSE(s->next_tuple());

    ASSERT_EQ(expected_k.size(), saved_positions.size());
    ASSERT_EQ(expected_k.size(), expected_next_k.size() + 1);

    for (uint32_t t = 0; t < 2; ++t) {
        uint32_t k1, k2, k;
        for (uint32_t i = 0; i < saved_positions.size(); ++i) {
            ASSERT_TRUE(s->rewind(saved_positions[i]));

            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_EQ(k, expected_k[i]) << t << ' ' << i << " 0";

            if (i != saved_positions.size() - 1) {
                ASSERT_TRUE(s->next_tuple());
                std::vector<NullableDatumRef> rec = s->get_record();
                ASSERT_EQ(rec.size(), 2);
                k1 = rec[0].GetUInt32() ^ s_reorder_mask;
                ASSERT_GE(k1, 0);
                ASSERT_LT(k1, n1);

                k2 = rec[1].GetUInt64() ^ s_reorder_mask;
                ASSERT_GE(k2, 0);
                ASSERT_LT(k2, n2);

                k = k1 * n2 + k2;
                ASSERT_EQ(k, expected_next_k[i]) << t << ' ' << i << " 1";
            } else {
                ASSERT_FALSE(s->next_tuple());
            }
        }

        s->rewind();
        ASSERT_TRUE(s->next_tuple());
    }

    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestRewindToMiddle2) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 10;
    const uint32_t n2 = 3000;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<Datum> saved_positions;
    std::vector<uint32_t> expected_k;
    std::vector<uint32_t> expected_next_k;
    std::vector<bool> found;
    found.clear();
    found.resize(n, false);
    uint32_t i = 0;
    for (uint32_t rewind_pos : { (uint32_t) n1 / 2,
                                 (uint32_t) n1,
                                 (uint32_t) n2,
                                 (uint32_t) n / 2 + n1 / 2,
                                 (uint32_t) n / 2 + n2 / 2,
                                 (uint32_t) n / 2 + n2,
                                 n - 1, n}) {
        uint32_t k1;
        uint32_t k2;
        uint32_t k;
        while (i < rewind_pos) {
            ASSERT_TRUE(s->next_tuple());
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;

            if (expected_next_k.size() < expected_k.size()) {
                expected_next_k.push_back(k);
            }
            ++i;
        }

        saved_positions.emplace_back(s->save_position());
        expected_k.push_back(k);
    }

    ASSERT_FALSE(s->next_tuple());

    ASSERT_EQ(expected_k.size(), saved_positions.size());
    ASSERT_EQ(expected_k.size(), expected_next_k.size() + 1);

    for (uint32_t t = 0; t < 2; ++t) {
        uint32_t k1, k2, k;
        for (uint32_t i = 0; i < saved_positions.size(); ++i) {
            ASSERT_TRUE(s->rewind(saved_positions[i]));

            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_EQ(k, expected_k[i]) << t << ' ' << i << " 0";

            if (i != saved_positions.size() - 1) {
                ASSERT_TRUE(s->next_tuple());
                std::vector<NullableDatumRef> rec = s->get_record();
                ASSERT_EQ(rec.size(), 2);
                k1 = rec[0].GetUInt32() ^ s_reorder_mask;
                ASSERT_GE(k1, 0);
                ASSERT_LT(k1, n1);

                k2 = rec[1].GetUInt64() ^ s_reorder_mask;
                ASSERT_GE(k2, 0);
                ASSERT_LT(k2, n2);

                k = k1 * n2 + k2;
                ASSERT_EQ(k, expected_next_k[i]) << t << ' ' << i << " 1";
            } else {
                ASSERT_FALSE(s->next_tuple());
            }
        }

        s->rewind();
        ASSERT_TRUE(s->next_tuple());
    }

    s->close();
    TDB_TEST_END
}

TEST_F(BasicTestCartesianProduct, TestRewindToMiddle3) {
    TDB_TEST_BEGIN

    const uint32_t n1 = 3000;
    const uint32_t n2 = 3000;
    std::unique_ptr<TempTable> p1 =
        CreateTempTable(n1, initoids::TYP_UINT4, s_f1);
    std::unique_ptr<TempTable> p2 =
        CreateTempTable(n2, initoids::TYP_UINT8, s_f2);
    std::unique_ptr<PlanNode> p3 = CartesianProduct::Create(std::move(p1),
                                                          std::move(p2));

    const Schema *output_sch = p3->get_output_schema();
    ASSERT_EQ(output_sch->GetNumFields(), 2);
    ASSERT_EQ(output_sch->GetFieldTypeId(0), initoids::TYP_UINT4);
    ASSERT_EQ(output_sch->GetFieldTypeId(1), initoids::TYP_UINT8);

    std::unique_ptr<PlanExecState> s = p3->create_exec_state();
    s->init();

    const uint32_t n = n1 * n2;
    std::vector<Datum> saved_positions;
    std::vector<uint32_t> expected_k;
    std::vector<uint32_t> expected_next_k;
    std::vector<bool> found;
    found.clear();
    found.resize(n, false);
    uint32_t i = 0;
    for (uint32_t rewind_pos : { (uint32_t) n1 / 2,
                                 (uint32_t) n1,
                                 (uint32_t) n1 * 2,
                                 (uint32_t) n / 2 + n1 / 2,
                                 (uint32_t) n / 2 + n1,
                                 (uint32_t) n / 2 + n1 / 2 + n1,
                                 n - 1, n}) {
        uint32_t k1;
        uint32_t k2;
        uint32_t k;
        while (i < rewind_pos) {
            ASSERT_TRUE(s->next_tuple());
            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_FALSE(found[k]) << "result ("
                << rec[0].GetUInt32()
                << ", "
                << rec[1].GetUInt64()
                <<") appeared more than once";
            found[k] = true;

            if (expected_next_k.size() < expected_k.size()) {
                expected_next_k.push_back(k);
            }
            ++i;
        }

        saved_positions.emplace_back(s->save_position());
        expected_k.push_back(k);
    }

    ASSERT_FALSE(s->next_tuple());

    ASSERT_EQ(expected_k.size(), saved_positions.size());
    ASSERT_EQ(expected_k.size(), expected_next_k.size() + 1);

    for (uint32_t t = 0; t < 2; ++t) {
        uint32_t k1, k2, k;
        for (uint32_t i = 0; i < saved_positions.size(); ++i) {
            ASSERT_TRUE(s->rewind(saved_positions[i]));

            std::vector<NullableDatumRef> rec = s->get_record();
            ASSERT_EQ(rec.size(), 2);
            k1 = rec[0].GetUInt32() ^ s_reorder_mask;
            ASSERT_GE(k1, 0);
            ASSERT_LT(k1, n1);

            k2 = rec[1].GetUInt64() ^ s_reorder_mask;
            ASSERT_GE(k2, 0);
            ASSERT_LT(k2, n2);

            k = k1 * n2 + k2;
            ASSERT_EQ(k, expected_k[i]) << t << ' ' << i << " 0";

            if (i != saved_positions.size() - 1) {
                ASSERT_TRUE(s->next_tuple());
                std::vector<NullableDatumRef> rec = s->get_record();
                ASSERT_EQ(rec.size(), 2);
                k1 = rec[0].GetUInt32() ^ s_reorder_mask;
                ASSERT_GE(k1, 0);
                ASSERT_LT(k1, n1);

                k2 = rec[1].GetUInt64() ^ s_reorder_mask;
                ASSERT_GE(k2, 0);
                ASSERT_LT(k2, n2);

                k = k1 * n2 + k2;
                ASSERT_EQ(k, expected_next_k[i]) << t << ' ' << i << " 1";
            } else {
                ASSERT_FALSE(s->next_tuple());
            }
        }

        s->rewind();
        ASSERT_TRUE(s->next_tuple());
    }

    s->close();
    TDB_TEST_END
}

}   // namespace taco

