#define DEFAULT_BUFPOOL_SIZE 100
#include "index/btree/TestBTree.h"

ABSL_FLAG(std::string, db_path, "",
        "set this to override the default db path that contains "
        "the required preloaded b-tree");

namespace taco {

using BasicTestBTreeSearch = TestBTree;

// Below are tests that require preloaded b-trees. We create a slightly
// different BasicTestBTreeSearch class that sets the default db path. However,
// caller can always overrides the path using the --db_path command line arg.

struct BasicTestBTreeSearch1: public TestBTree {
protected:
    void SetUp() override {
        TestEnableLogging();
        g_test_existing_db_path = absl::GetFlag(FLAGS_db_path);
        if (!g_test_existing_db_path.empty()) {
            LOG(kInfo, "Using the user provided db path %s",
                        g_test_existing_db_path);
        } else {
            g_test_existing_db_path =
                SRCDIR "/data/preloaded_btree/btree_full_scan_fixedlen";
            LOG(kInfo, "Using the default db path %s", g_test_existing_db_path);
        }
        TestDisableLogging();

        TestBTree::SetUp();
    }
};

TEST_F(BasicTestBTreeSearch1, TestBTreeFullScanFixedlen) {
    TDB_TEST_BEGIN

    // We created a dummy table to indicate this is the preloaded DB with
    // the B-tree we test on.
    Oid dummy_tabid = g_catcache->FindTableByName("TestBTreeFullScanFixedlenDummyTable");
    ASSERT_NE(dummy_tabid, InvalidOid) <<
        "The current DB instance does not contain the preloaded B-tree we are "
        "expecting.";

    std::vector<int64_t> keys;
    keys.reserve(40001);
    for (int64_t i = 1; i <= 40000; ++i) {
        keys.emplace_back(get_ikey(i));
    }
    keys.emplace_back(get_ikey(2022));

    std::sort(keys.begin(), keys.end());

    std::unique_ptr<Index::Iterator> it;
    ASSERT_NO_ERROR(it = m_idx_1->StartScan(nullptr, false, nullptr, false));
    size_t now = 0;
    bool flag = false;
    while (it->Next()) {
        auto key = read_f1_payload(it->GetCurrentItem().GetData());
        auto recid = it->GetCurrentRecordId();
        ASSERT_EQ(key, keys[now]);

        if (keys[now] == get_ikey(2022) && flag) {
            ASSERT_EQ(RecordId(101, (SlotId)(keys[now] + 1)), recid);
        } else {
            ASSERT_EQ(RecordId(100, (SlotId)(keys[now] + 1)), recid);

            if (keys[now] == get_ikey(2022)) flag = true;
        }

        ++now;
    }
    ASSERT_EQ(now, keys.size());
    it->EndScan();

    TDB_TEST_END
}

struct BasicTestBTreeSearch2: public TestBTree {
protected:
    void SetUp() override {
        TestEnableLogging();
        g_test_existing_db_path = absl::GetFlag(FLAGS_db_path);
        if (!g_test_existing_db_path.empty()) {
            LOG(kInfo, "Using the user provided db path %s" ,
                        g_test_existing_db_path);
        } else {
            g_test_existing_db_path =
                SRCDIR "/data/preloaded_btree/btree_range_scan_fixedlen";
            LOG(kInfo, "Using the default db path %s", g_test_existing_db_path);
        }
        TestDisableLogging();

        TestBTree::SetUp();
    }
};

TEST_F(BasicTestBTreeSearch2, TestBTreeRangeScanFixedlen) {
    TDB_TEST_BEGIN

    // We created a dummy table to indicate this is the preloaded DB with
    // the B-tree we test on.
    Oid dummy_tabid = g_catcache->FindTableByName("TestBTreeRangeScanFixedlenDummyTable");
    ASSERT_NE(dummy_tabid, InvalidOid) <<
        "The current DB instance does not contain the preloaded B-tree we are "
        "expecting.";

    std::vector<int64_t> keys;
    keys.reserve(40001);
    for (int64_t i = 1; i <= 40000; ++i) {
        keys.emplace_back(get_ikey(i));
    }

    keys.emplace_back(get_ikey(2020));

    std::sort(keys.begin(), keys.end());

    std::unique_ptr<Index::Iterator> it;
    auto low = get_key_f1(1982)->Copy();
    std::vector<Datum> low_data;
    low->DeepCopy(m_idx_1->GetKeySchema(), low_data);
    auto high = get_key_f1(1296);
    ASSERT_NO_ERROR(it = m_idx_1->StartScan(low.get(), true, high, false));
    auto ref_it_low = std::upper_bound(keys.begin(), keys.end(), get_ikey(1982));
    auto ref_it_high = std::upper_bound(keys.begin(), keys.end(), get_ikey(1296));
    auto ref_it = ref_it_low;
    bool flag = false;
    size_t cnt = 0;
    while (it->Next()) {
        auto key = read_f1_payload(it->GetCurrentItem().GetData());
        auto recid = it->GetCurrentRecordId();
        ASSERT_EQ(key, *ref_it);

        if (*ref_it == get_ikey(2020) && flag) {
            ASSERT_EQ(RecordId(101, (SlotId)((*ref_it) + 1)), recid);
        } else {
            ASSERT_EQ(RecordId(100, (SlotId)((*ref_it) + 1)), recid);

            if (*ref_it == get_ikey(2020)) {
                flag = true;
            }
        }
        ++cnt;
        ++ref_it;
    }
    ASSERT_EQ(cnt, ref_it_high - ref_it_low);

    it->EndScan();

    TDB_TEST_END
}

struct BasicTestBTreeSearch3: public TestBTree {
protected:
    void SetUp() override {
        TestEnableLogging();
        g_test_existing_db_path = absl::GetFlag(FLAGS_db_path);
        if (!g_test_existing_db_path.empty()) {
            LOG(kInfo, "Using the user provided db path %s" ,
                        g_test_existing_db_path);
        } else {
            g_test_existing_db_path =
                SRCDIR "/data/preloaded_btree/btree_full_scan_varlen";
            LOG(kInfo, "Using the default db path %s", g_test_existing_db_path);
        }
        TestDisableLogging();

        TestBTree::SetUp();
    }
};

TEST_F(BasicTestBTreeSearch3, TestBTreeFullScanVarlen) {
    TDB_TEST_BEGIN

    uint32_t seed;

    // We created a dummy table to indicate this is the preloaded DB with
    // the B-tree we test on. We also store the seed as the first row in the
    // table.
    Oid dummy_tabid = g_catcache->FindTableByName("TestBTreeFullScanVarlenDummyTable");
    ASSERT_NE(dummy_tabid, InvalidOid) <<
        "The current DB instance does not contain the preloaded B-tree we are "
        "expecting.";
    {
        std::shared_ptr<const TableDesc> dummy_tabdesc =
            g_catcache->FindTableDesc(dummy_tabid);
        ASSERT_NE(dummy_tabdesc.get(), nullptr);
        std::unique_ptr<Table> tab = Table::Create(std::move(dummy_tabdesc));
        const Schema *sch = tab->GetTableDesc()->GetSchema();
        ASSERT_EQ(sch->GetNumFields(), 1);
        ASSERT_EQ(sch->GetFieldTypeId(0), initoids::TYP_UINT4);

        // get the seed
        auto iter = tab->StartScan();
        ASSERT_TRUE(iter.Next());
        const char *payload = iter.GetCurrentRecord().GetData();
        seed = sch->GetField(0, payload).GetUInt32();
    }

    // this random number generator should use the same seed as we generated
    // the data
    std::mt19937 gen(seed);
    std::uniform_int_distribution<size_t> dis(190, 380);
    std::vector<std::pair<std::string, RecordId>> keys;
    for (int64_t i = 1; i <= 4000; ++i) {
        size_t len = dis(gen);
        RecordId recid{100, (SlotId)(get_ikey(i) + 1)};
        keys.push_back({cast_as_string(get_skey(i, len)), recid});
    }

    RecordId recid{123, (SlotId)(get_ikey(2016) + 1)};
    keys.push_back({cast_as_string(get_skey(2016, 264)), recid});

    RecordId recid2{321, (SlotId)(get_ikey(2016) + 1)};
    keys.push_back({cast_as_string(get_skey(2016, 311)), recid2});

    std::sort(keys.begin(), keys.end(),
        [](const std::pair<std::string, RecordId> &left, const std::pair<std::string, RecordId>& right) {
            return (left.first < right.first) || (left.first == right.first && left.second < right.second);
        });

    std::unique_ptr<Index::Iterator> it;
    ASSERT_NO_ERROR(it = m_idx_2->StartScan(nullptr, false, nullptr, false));
    size_t now = 0;
    while (it->Next()) {
        auto key = read_f2_payload(it->GetCurrentItem().GetData());
        auto recid = it->GetCurrentRecordId();
        ASSERT_EQ(key, keys[now].first);
        ASSERT_EQ(recid, keys[now].second);

        ++now;
    }
    ASSERT_EQ(now, keys.size());
    it->EndScan();

    TDB_TEST_END
}

struct BasicTestBTreeSearch4: public TestBTree {
protected:
    void SetUp() override {
        TestEnableLogging();
        g_test_existing_db_path = absl::GetFlag(FLAGS_db_path);
        if (!g_test_existing_db_path.empty()) {
            LOG(kInfo, "Using the user provided db path %s" ,
                        g_test_existing_db_path);
        } else {
            g_test_existing_db_path =
                SRCDIR "/data/preloaded_btree/btree_range_scan_varlen";
            LOG(kInfo, "Using the default db path %s", g_test_existing_db_path);
        }
        TestDisableLogging();

        TestBTree::SetUp();
    }
};

TEST_F(BasicTestBTreeSearch4, TestBTreeRangeScanVarlen) {
    TDB_TEST_BEGIN

    uint32_t seed;

    // We created a dummy table to indicate this is the preloaded DB with
    // the B-tree we test on. We also store the seed as the first row in the
    // table.
    Oid dummy_tabid = g_catcache->FindTableByName("TestBTreeRangeScanVarlenDummyTable");
    ASSERT_NE(dummy_tabid, InvalidOid) <<
        "The current DB instance does not contain the preloaded B-tree we are "
        "expecting.";
    {
        std::shared_ptr<const TableDesc> dummy_tabdesc =
            g_catcache->FindTableDesc(dummy_tabid);
        ASSERT_NE(dummy_tabdesc.get(), nullptr);
        std::unique_ptr<Table> tab = Table::Create(std::move(dummy_tabdesc));
        const Schema *sch = tab->GetTableDesc()->GetSchema();
        ASSERT_EQ(sch->GetNumFields(), 1);
        ASSERT_EQ(sch->GetFieldTypeId(0), initoids::TYP_UINT4);

        // get the seed
        auto iter = tab->StartScan();
        ASSERT_TRUE(iter.Next());
        const char *payload = iter.GetCurrentRecord().GetData();
        seed = sch->GetField(0, payload).GetUInt32();
    }

    std::mt19937 gen(seed);
    std::uniform_int_distribution<size_t> dis(190, 380);
    std::vector<std::pair<std::string, RecordId>> keys;
    for (int64_t i = 1; i <= 4000; ++i) {
        size_t len = dis(gen);
        RecordId recid{100, (SlotId)(get_ikey(i) + 1)};
        keys.push_back({cast_as_string(get_skey(i, len)), recid});
    }

    RecordId recid{123, (SlotId)(get_ikey(1993) + 1)};
    keys.push_back({cast_as_string(get_skey(1993, 301)), recid});

    RecordId recid2{321, (SlotId)(get_ikey(1993) + 1)};
    keys.push_back({cast_as_string(get_skey(1993, 273)), recid2});

    auto cmp = [](const std::pair<std::string, RecordId> &left, const std::pair<std::string, RecordId>& right) {
            return (left.first < right.first) || (left.first == right.first && left.second < right.second);
        };
    std::sort(keys.begin(), keys.end(), cmp);

    std::unique_ptr<Index::Iterator> it;
    auto low = get_key_f2(2077, 180)->Copy();
    std::vector<Datum> low_data;
    low->DeepCopy(m_idx_2->GetKeySchema(), low_data);
    auto high = get_key_f2(1069, 360);
    ASSERT_NO_ERROR(it = m_idx_2->StartScan(low.get(), false, high, true));

    auto ref_it_low = std::lower_bound(keys.begin(), keys.end(),
        std::make_pair(cast_as_string(get_skey(2077, 180)), INFINITY_RECORDID), cmp);
    auto ref_it_high = std::lower_bound(keys.begin(), keys.end(),
        std::make_pair(cast_as_string(get_skey(1069, 360)), INFINITY_RECORDID), cmp);
    auto ref_it = ref_it_low;
    size_t cnt = 0;
    while (it->Next()) {
        auto key = read_f2_payload(it->GetCurrentItem().GetData());
        auto recid = it->GetCurrentRecordId();
        ASSERT_EQ(key, ref_it->first);
        ASSERT_EQ(recid, ref_it->second);

        ++ref_it;
        ++cnt;
    }
    ASSERT_EQ(cnt, ref_it_high - ref_it_low);
    it->EndScan();

    TDB_TEST_END
}

}   // namespace taco
