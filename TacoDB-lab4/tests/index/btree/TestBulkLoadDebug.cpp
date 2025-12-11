#include "base/TDBDBTest.h"
#include "catalog/CatCache.h"
#include "catalog/TableDesc.h"
#include "catalog/IndexDesc.h"
#include "index/btree/BTree.h"
#include "index/btree/BTreeInternal.h"
#include "storage/Table.h"
#include "storage/BufferManager.h"
#include "storage/FileManager.h"
#include "storage/VarlenDataPage.h"
#include <iostream>
#include <chrono>
#include <vector>
#include <set>

namespace taco {

class TestBulkLoadDebug : public TDBDBTest {
protected:
    // Helper to compute load factor statistics for an index
    struct LoadFactorStats {
        double avg_lf = 0.0;
        double min_lf = 1.0;
        double max_lf = 0.0;
        int num_pages = 0;
        int num_violations = 0;  // Pages with LF > 0.9
        int tree_height = 0;
        std::vector<double> page_load_factors;
    };
    
    LoadFactorStats ComputeLoadFactorStats(const IndexDesc* idxdesc) {
        LoadFactorStats stats;
        FileId fid = idxdesc->GetIndexEntry()->idxfid();
        std::unique_ptr<File> vfile = g_fileman->Open(fid);
        
        std::cout << "[DEBUG] Starting load factor computation for fid=" << fid << std::endl;
        
        // Read meta page to get root
        PageNumber meta_pid = vfile->GetFirstPageNumber();
        PageNumber root_pid;
        {
            char* meta_buf;
            ScopedBufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf, fid);
            BTreeMetaPageData* meta = (BTreeMetaPageData*)meta_buf;
            root_pid = meta->m_root_pid;
            std::cout << "[DEBUG] Root pid: " << root_pid << std::endl;
        }
        
        if (root_pid == INVALID_PID) {
            std::cout << "[DEBUG] Invalid root PID, returning empty stats" << std::endl;
            return stats;
        }
        
        // BFS to traverse all pages and compute statistics
        // Use a set to detect cycles
        std::set<PageNumber> visited_pages;
        std::vector<PageNumber> current_level = {root_pid};
        stats.tree_height = 1;
        int max_pages = 10000;  // Safety limit
        
        std::cout << "[DEBUG] Starting BFS traversal" << std::endl;
        
        while (!current_level.empty() && stats.num_pages < max_pages) {
            std::vector<PageNumber> next_level;
            std::cout << "[DEBUG] Processing level " << stats.tree_height 
                     << " with " << current_level.size() << " pages" << std::endl;
            
            for (PageNumber pid : current_level) {
                // Check for cycles
                if (visited_pages.count(pid)) {
                    std::cout << "[ERROR] Cycle detected! Page " << pid << " already visited!" << std::endl;
                    continue;
                }
                visited_pages.insert(pid);
                
                std::cout << "[DEBUG] Processing page " << pid << std::endl;
                
                // Use a scoped block to ensure buffer is unpinned
                {
                    char* page_buf;
                    ScopedBufferId bufid = g_bufman->PinPage(pid, &page_buf, fid);
                    
                    // Get page header
                    VarlenDataPage vpage(page_buf);
                    BTreePageHeaderData* page_hdr = 
                        (BTreePageHeaderData*)(vpage.GetUserData());
                    
                bool is_leaf = (page_hdr->m_flags & BTREE_PAGE_ISLEAF);
                bool is_root = (page_hdr->m_flags & BTREE_PAGE_ISROOT);
                std::cout << "[DEBUG]   Page flags: 0x" << std::hex << page_hdr->m_flags << std::dec
                         << " (is_root=" << is_root << ", is_leaf=" << is_leaf << ")" << std::endl;
                int record_count = 0;
                    
                    // Calculate load factor
                    size_t used_space = sizeof(PageHeaderData) + BTreePageHeaderSize;
                    
                    // Add space for records
                    for (SlotId sid = vpage.GetMinSlotId(); sid <= vpage.GetMaxSlotId(); sid++) {
                        if (vpage.IsOccupied(sid)) {
                            FieldOffset reclen;
                            vpage.GetRecordBuffer(sid, &reclen);
                            used_space += reclen + sizeof(SlotId);
                            record_count++;
                        }
                    }
                    
                    double lf = static_cast<double>(used_space) / PAGE_SIZE;
                    
                    // Only count leaf pages for load factor statistics
                    if (is_leaf) {
                        stats.page_load_factors.push_back(lf);
                        stats.avg_lf += lf;
                        stats.min_lf = std::min(stats.min_lf, lf);
                        stats.max_lf = std::max(stats.max_lf, lf);
                        stats.num_pages++;
                        
                        if (lf > 0.9) {
                            stats.num_violations++;
                        }
                    }
                    
                    std::cout << "[DEBUG]   Page " << pid << ": " 
                             << (is_leaf ? "LEAF" : "INTERNAL")
                             << ", records=" << record_count
                             << ", used=" << used_space << "/" << PAGE_SIZE
                             << ", lf=" << lf << std::endl;
                    
                    // If this is an internal node, add children to next level
                    if (!is_leaf) {
                        std::cout << "[DEBUG]   Internal node, reading children..." << std::endl;
                        for (SlotId sid = vpage.GetMinSlotId(); sid <= vpage.GetMaxSlotId(); sid++) {
                            if (vpage.IsOccupied(sid)) {
                                FieldOffset reclen;
                                const char* rec_data = vpage.GetRecordBuffer(sid, &reclen);
                                if (reclen >= sizeof(BTreeInternalRecordHeaderData)) {
                                    BTreeInternalRecordHeaderData* int_hdr = 
                                        (BTreeInternalRecordHeaderData*)rec_data;
                                    PageNumber child_pid = int_hdr->m_child_pid;
                                    std::cout << "[DEBUG]     Child: " << child_pid << std::endl;
                                    next_level.push_back(child_pid);
                                } else {
                                    std::cout << "[ERROR]     Invalid internal record length: " << reclen << std::endl;
                                }
                            }
                        }
                    }
                    
                    // Buffer will be automatically unpinned when bufid goes out of scope
                }
                
                std::cout << "[DEBUG]   Page " << pid << " processed and unpinned" << std::endl;
            }
            
            if (!next_level.empty()) {
                stats.tree_height++;
                current_level = next_level;
            } else {
                break;
            }
        }
        
        if (stats.num_pages >= max_pages) {
            std::cout << "[ERROR] Hit max page limit! Possible infinite loop" << std::endl;
        }
        
        if (stats.num_pages > 0) {
            stats.avg_lf /= stats.num_pages;
        }
        
        std::cout << "[DEBUG] Load factor computation complete. Processed " 
                 << stats.num_pages << " pages" << std::endl;
        
        return stats;
    }
    
    void PrintLoadFactorStats(const LoadFactorStats& stats) {
        std::cout << "[STATS] Tree height: " << stats.tree_height << std::endl;
        std::cout << "[STATS] Leaf pages: " << stats.num_pages << std::endl;
        std::cout << "[STATS] Avg leaf load factor: " << stats.avg_lf << std::endl;
        std::cout << "[STATS] Min leaf load factor: " << stats.min_lf << std::endl;
        std::cout << "[STATS] Max leaf load factor: " << stats.max_lf << std::endl;
        std::cout << "[STATS] Leaf pages with LF > 0.9: " << stats.num_violations << std::endl;
        
        // Print distribution
        int buckets[10] = {0};
        for (double lf : stats.page_load_factors) {
            int bucket = std::min(9, static_cast<int>(lf * 10));
            buckets[bucket]++;
        }
        std::cout << "[STATS] Load factor distribution:" << std::endl;
        for (int i = 0; i < 10; i++) {
            if (buckets[i] > 0) {
                std::cout << "  " << (i*10) << "-" << ((i+1)*10) << "%: " 
                         << buckets[i] << " pages" << std::endl;
            }
        }
    }
};

// Test 1: Basic bulk load with load factor verification
TEST_F(TestBulkLoadDebug, TestLoadFactorSmall) {
    TDB_TEST_BEGIN

    std::cout << "[TEST] Starting TestLoadFactorSmall" << std::endl;
    
    g_db->CreateTable("test_table", {initoids::TYP_INT8}, {0}, {}, {false});
    
    Oid tabid = g_catcache->FindTableByName("test_table");
    ASSERT_NE(tabid, InvalidOid);
    auto tabdesc = g_catcache->FindTableDesc(tabid);
    
    std::cout << "[TEST] Inserting 200 records..." << std::endl;
    
    // Insert 200 records to properly test load factor
    {
        std::unique_ptr<Table> table = Table::Create(tabdesc);
        const Schema *schema = tabdesc->GetSchema();
        
        for (int64_t i = 0; i < 200; i++) {
            std::vector<Datum> data;
            data.emplace_back(Datum::From(i));
            maxaligned_char_buf buf;
            schema->WritePayloadToBuffer(data, buf);
            Record rec(buf);
            table->InsertRecord(rec);
        }
    }
    
    // Create the index which will trigger bulk load
    std::cout << "[TEST] Creating index with bulk load..." << std::endl;
    auto start = std::chrono::high_resolution_clock::now();
    g_db->CreateIndex("test_idx", tabid, IDXTYP(BTREE), false, {0});
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
    
    Oid idxid = g_catcache->FindIndexByName("test_idx");
    auto idxdesc = g_catcache->FindIndexDesc(idxid);
    
    std::cout << "[INFO] Bulk load time for 200 records: " << duration << " us" << std::endl;
    
    std::cout << "[TEST] Computing load factor stats..." << std::endl;
    
    // Compute and verify load factor
    LoadFactorStats stats = ComputeLoadFactorStats(idxdesc.get());
    PrintLoadFactorStats(stats);
    
    std::cout << "[TEST] Verifying load factor assertions..." << std::endl;
    
    // Critical assertions
    // For bulk loading, we expect all pages except possibly the last to be within 70-90%
    // The average might be lower due to the last page being underfilled
    if (stats.num_pages > 1) {
        // With multiple pages, check that max is in range (all full pages should be 70-90%)
        EXPECT_LE(stats.max_lf, 0.90) << "Full pages should have load factor <= 90%";
        EXPECT_GE(stats.max_lf, 0.70) << "Full pages should have load factor >= 70%";
        // Average might be lower due to last page
        EXPECT_GE(stats.avg_lf, 0.40) << "Average load factor too low even accounting for last page";
    } else {
        // With single page, it might not be full
        EXPECT_LE(stats.max_lf, 0.90) << "Load factor should be <= 90%";
    }
    EXPECT_LE(stats.num_violations, 0) << "No pages should exceed 90% load factor";
    EXPECT_LT(stats.max_lf, 1.001) << "Max load factor should not exceed 100%";
    
    std::cout << "[TEST] Verifying sorting..." << std::endl;
    
    // Verify sorting
    auto idx = BTree::Create(idxdesc);
    auto iter = idx->StartScan(nullptr, false, nullptr, false);
    
    int count = 0;
    int64_t prev_value = -1;
    while (iter->Next()) {
        const Record& rec = iter->GetCurrentItem();
        Datum key = idxdesc->GetKeySchema()->GetField(0, rec.GetData());
        int64_t value = key.GetInt64();
        EXPECT_GT(value, prev_value) << "Records should be in sorted order";
        prev_value = value;
        count++;
    }
    EXPECT_EQ(count, 200) << "All records should be present";
    iter->EndScan();
    
    std::cout << "[PASS] TestLoadFactorSmall completed successfully" << std::endl;
    
    TDB_TEST_END
}

// Test 2: Larger dataset to test multi-level tree  
TEST_F(TestBulkLoadDebug, TestLoadFactorLarge) {
    TDB_TEST_BEGIN

    std::cout << "[TEST] Starting TestLoadFactorLarge" << std::endl;
    
    g_db->CreateTable("test_table_large", {initoids::TYP_INT8}, {0}, {}, {false});
    
    Oid tabid = g_catcache->FindTableByName("test_table_large");
    auto tabdesc = g_catcache->FindTableDesc(tabid);
    
    std::cout << "[TEST] Inserting 10000 records..." << std::endl;
    
    // Insert 10000 records to force internal nodes
    {
        std::unique_ptr<Table> table = Table::Create(tabdesc);
        const Schema *schema = tabdesc->GetSchema();
        
        for (int64_t i = 0; i < 10000; i++) {
            std::vector<Datum> data;
            data.emplace_back(Datum::From(i));
            maxaligned_char_buf buf;
            schema->WritePayloadToBuffer(data, buf);
            Record rec(buf);
            table->InsertRecord(rec);
        }
    }
    
    std::cout << "[TEST] Creating index with bulk load..." << std::endl;
    auto start = std::chrono::high_resolution_clock::now();
    g_db->CreateIndex("test_idx_large", tabid, IDXTYP(BTREE), false, {0});
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
    
    std::cout << "[INFO] Bulk load time for 10000 records: " << duration << " us" << std::endl;
    
    Oid idxid = g_catcache->FindIndexByName("test_idx_large");
    auto idxdesc = g_catcache->FindIndexDesc(idxid);
    
    std::cout << "[TEST] Computing load factor stats..." << std::endl;
    
    LoadFactorStats stats = ComputeLoadFactorStats(idxdesc.get());
    PrintLoadFactorStats(stats);
    
    std::cout << "[TEST] Verifying load factor assertions..." << std::endl;
    
    // Should create a multi-level tree
    EXPECT_GE(stats.tree_height, 2) << "Should have at least 2 levels for 10000 records";
    EXPECT_LE(stats.avg_lf, 0.90) << "Average load factor should be <= 90%";
    EXPECT_GE(stats.avg_lf, 0.70) << "Average load factor should be >= 70%";
    
    // Allow some violations but not too many (max 5% of pages)
    int max_violations = std::max(5, stats.num_pages / 20);
    EXPECT_LE(stats.num_violations, max_violations) 
        << "Too many pages with LF > 90%: " << stats.num_violations 
        << " out of " << stats.num_pages;
    
    // Performance check - should be reasonably fast
    EXPECT_LT(duration, 500000) << "Bulk load should complete in < 500ms for 10000 records";
    
    std::cout << "[TEST] Verifying all records present and sorted..." << std::endl;
    
    // Verify all records present and sorted
    auto idx = BTree::Create(idxdesc);
    auto iter = idx->StartScan(nullptr, false, nullptr, false);
    
    int count = 0;
    int64_t prev_value = -1;
    while (iter->Next()) {
        const Record& rec = iter->GetCurrentItem();
        Datum key = idxdesc->GetKeySchema()->GetField(0, rec.GetData());
        int64_t value = key.GetInt64();
        if (value <= prev_value) {
            std::cout << "[ERROR] Order violation at position " << count 
                     << ": " << prev_value << " >= " << value << std::endl;
        }
        EXPECT_GT(value, prev_value) << "Records should be in sorted order";
        prev_value = value;
        count++;
    }
    EXPECT_EQ(count, 10000) << "All records should be present";
    iter->EndScan();
    
    std::cout << "[PASS] TestLoadFactorLarge completed successfully" << std::endl;
    
    TDB_TEST_END
}

// Test 3: Performance test
TEST_F(TestBulkLoadDebug, TestPerformance) {
    TDB_TEST_BEGIN

    std::cout << "[TEST] Starting TestPerformance" << std::endl;
    
    g_db->CreateTable("test_table_perf", {initoids::TYP_INT8}, {0}, {}, {false});
    
    Oid tabid = g_catcache->FindTableByName("test_table_perf");
    auto tabdesc = g_catcache->FindTableDesc(tabid);
    
    // Insert 5000 records
    {
        std::unique_ptr<Table> table = Table::Create(tabdesc);
        const Schema *schema = tabdesc->GetSchema();
        
        for (int64_t i = 0; i < 5000; i++) {
            std::vector<Datum> data;
            data.emplace_back(Datum::From(i));
            maxaligned_char_buf buf;
            schema->WritePayloadToBuffer(data, buf);
            Record rec(buf);
            table->InsertRecord(rec);
        }
    }
    
    auto start = std::chrono::high_resolution_clock::now();
    g_db->CreateIndex("test_idx_perf", tabid, IDXTYP(BTREE), false, {0});
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
    
    std::cout << "[INFO] Bulk load time for 5000 records: " << duration << " us" << std::endl;
    
    EXPECT_LT(duration, 200000) << "Bulk load should complete in < 200ms for 5000 records";
    
    Oid idxid = g_catcache->FindIndexByName("test_idx_perf");
    auto idxdesc = g_catcache->FindIndexDesc(idxid);
    auto idx = BTree::Create(idxdesc);
    auto iter = idx->StartScan(nullptr, false, nullptr, false);
    
    int count = 0;
    while (iter->Next()) {
        count++;
    }
    
    EXPECT_EQ(count, 5000) << "All records should be present";
    iter->EndScan();
    
    std::cout << "[PASS] TestPerformance completed successfully" << std::endl;
    
    TDB_TEST_END
}

} // namespace taco
