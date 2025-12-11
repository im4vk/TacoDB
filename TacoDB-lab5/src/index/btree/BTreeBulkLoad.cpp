#include "index/btree/BTreeInternal.h"

#include <absl/flags/declare.h>
#include <absl/flags/flag.h>

#include "catalog/CatCache.h"
#include "extsort/ExternalSort.h"
#include "storage/FileManager.h"
#include "storage/BufferManager.h"
#include "utils/builtin_funcs.h"

// You must perform the initial external sorting using n-ways merges as
// specified by this flag. To read from this flag,
// use absl::GetFlag(FLAGS_sort_nways) -- this gives you a size_t value.
ABSL_DECLARE_FLAG(size_t, sort_nways);

namespace taco {

// Forward declare structures from VarlenDataPage for accessing page internals
struct SlotData {
    FieldOffset m_off;
    FieldOffset m_len;
};

struct VarlenDataPageHeader {
    PageHeaderData  m_ph;
    FieldOffset     m_ph_sz;
    FieldOffset     m_fs_begin;
    bool            m_has_hole : 1;
    bool            : 1;
    SlotId          m_cnt : 14;
    SlotId          :2;
    SlotId          m_nslots : 14;
};

/*!
 * Adapter to convert BulkLoadIterator to ItemIterator for external sorting.
 * This iterator serializes (key, recid) pairs as B-tree leaf records.
 */
class BTreeBulkLoadItemIterator : public ItemIterator {
public:
    BTreeBulkLoadItemIterator(BulkLoadIterator& iter, const IndexDesc* idxdesc)
    : m_iter(iter)
    , m_idxdesc(idxdesc)
    , m_record_buffer(PAGE_SIZE)  // Allocate enough space for any record
    {}

    bool Next() override {
        return m_iter.Next();
    }

    const char* GetCurrentItem(FieldOffset& p_reclen) override {
        // Get current key and recid from bulk load iterator
        const IndexKey* key = m_iter.GetCurrentKey();
        const RecordId& recid = m_iter.GetCurrentRecordId();
        
        // Serialize as a B-tree leaf record: header + key payload
        // Convert IndexKey to vector of NullableDatumRef
        std::vector<NullableDatumRef> key_data = key->ToNullableDatumVector();
        
        // Serialize key data using schema
        const Schema* key_schema = m_idxdesc->GetKeySchema();
        maxaligned_char_buf payload_buf;
        FieldOffset payload_len = key_schema->WritePayloadToBuffer(key_data, payload_buf);
        
        // Now copy header + payload into record buffer
        BTreeLeafRecordHeaderData* hdr = 
            reinterpret_cast<BTreeLeafRecordHeaderData*>(m_record_buffer.data());
        hdr->m_recid = recid;
        memcpy(m_record_buffer.data() + BTreeLeafRecordHeaderSize, 
               payload_buf.data(), payload_len);
        
        p_reclen = BTreeLeafRecordHeaderSize + payload_len;
        return m_record_buffer.data();
    }

    bool SupportsRewind() const override {
        return false;
    }

    uint64_t SavePosition() const override {
        return 0;
    }

    void Rewind(uint64_t pos) override {
        // Not supported
    }

    void EndScan() override {
        m_iter.EndScan();
    }

private:
    BulkLoadIterator& m_iter;
    const IndexDesc* m_idxdesc;
    std::vector<char> m_record_buffer;
};

void
BTree::BulkLoad(BulkLoadIterator &iter) {
    const IndexDesc* idxdesc = GetIndexDesc();
    const Schema* key_schema = idxdesc->GetKeySchema();
    FileId fid = idxdesc->GetIndexEntry()->idxfid();
    std::unique_ptr<File> vfile = g_fileman->Open(fid);
    
    // Step 1: External sort the input data
    // Create comparison function for B-tree records
    FieldOffset idxncols = idxdesc->GetIndexEntry()->idxncols();
    std::vector<FunctionInfo> lt_funcs, eq_funcs;
    lt_funcs.reserve(idxncols);
    eq_funcs.reserve(idxncols);
    
    for (FieldOffset idxcolid = 0; idxcolid < idxncols; ++idxcolid) {
        Oid idxcolltfuncid = idxdesc->GetIndexColumnEntry(idxcolid)->idxcolltfuncid();
        FunctionInfo lt_func = FindBuiltinFunction(idxcolltfuncid);
        ASSERT((bool) lt_func);
        lt_funcs.emplace_back(std::move(lt_func));
        
        Oid idxcoleqfuncid = idxdesc->GetIndexColumnEntry(idxcolid)->idxcoleqfuncid();
        FunctionInfo eq_func = FindBuiltinFunction(idxcoleqfuncid);
        ASSERT((bool) eq_func);
        eq_funcs.emplace_back(std::move(eq_func));
    }
    
    auto compare_func = [key_schema, lt_funcs, eq_funcs](const char* item1, const char* item2) -> int {
        // Extract payloads and headers from B-tree leaf records
        const char* payload1 = item1 + BTreeLeafRecordHeaderSize;
        const char* payload2 = item2 + BTreeLeafRecordHeaderSize;
        
        const BTreeLeafRecordHeaderData* hdr1 = 
            reinterpret_cast<const BTreeLeafRecordHeaderData*>(item1);
        const BTreeLeafRecordHeaderData* hdr2 = 
            reinterpret_cast<const BTreeLeafRecordHeaderData*>(item2);
        
        // Deserialize both keys
        std::vector<Datum> key1 = key_schema->DissemblePayload(payload1);
        std::vector<Datum> key2 = key_schema->DissemblePayload(payload2);
        
        // Compare field by field
        for (FieldId i = 0; i < key_schema->GetNumFields(); ++i) {
            bool isnull1 = key1[i].isnull();
            bool isnull2 = key2[i].isnull();
            
            // NULL is smaller than any non-NULL, two NULLs are equal
            if (isnull1 && isnull2) continue;
            if (isnull1) return -1;
            if (isnull2) return 1;
            
            // Both non-NULL, use comparison functions
            Datum lt_result = FunctionCall(lt_funcs[i], key1[i], key2[i]);
            if (lt_result.GetBool()) return -1;  // key1 < key2
            
            Datum eq_result = FunctionCall(eq_funcs[i], key1[i], key2[i]);
            if (!eq_result.GetBool()) return 1;  // key1 > key2
            
            // key1 == key2 for this field, continue to next field
        }
        
        // Keys are equal, compare by RecordId
        if (hdr1->m_recid < hdr2->m_recid) return -1;
        if (hdr1->m_recid > hdr2->m_recid) return 1;
        return 0;
    };
    
    // Create external sort instance
    size_t merge_ways = absl::GetFlag(FLAGS_sort_nways);
    std::unique_ptr<ExternalSort> sorter = ExternalSort::Create(compare_func, merge_ways);
    
    // Wrap bulk load iterator
    BTreeBulkLoadItemIterator item_iter(iter, idxdesc);
    
    // Perform sorting
    std::unique_ptr<ItemIterator> sorted_iter = sorter->Sort(&item_iter);
    
    // Helper functions to read/write pages using BufferManager
    auto write_page = [fid](PageNumber pid, const char* buf) {
        char* buf_ptr;
        ScopedBufferId bufid = g_bufman->PinPage(pid, &buf_ptr, fid);
        memcpy(buf_ptr + sizeof(PageHeaderData), buf + sizeof(PageHeaderData),
               PAGE_SIZE - sizeof(PageHeaderData));
        g_bufman->MarkDirty(bufid);
    };
    
    // Step 2: Build B-tree bottom-up with SINGLE-PASS sibling pointer setup
    // Target load factor: 80% (will be between 70-90%)
    
    // Build leaf level - track prev page for sibling pointers  
    std::vector<PageNumber> leaf_pages;
    char page_buf[PAGE_SIZE];
    char prev_page_buf[PAGE_SIZE];  // For updating prev page's next pointer
    PageNumber prev_leaf_pid = INVALID_PID;
    
    BTreePageHeaderData::Initialize(page_buf, BTREE_PAGE_ISLEAF, INVALID_PID, INVALID_PID);
    VarlenDataPage current_page(page_buf);
    
    auto get_header = [&page_buf]() -> VarlenDataPageHeader* {
        return reinterpret_cast<VarlenDataPageHeader*>(page_buf);
    };
    
    while (sorted_iter->Next()) {
        FieldOffset reclen;
        const char* rec_data = sorted_iter->GetCurrentItem(reclen);
        
        FieldOffset aligned_reclen = MAXALIGN(reclen);
        VarlenDataPageHeader* hdr = get_header();
        
        FieldOffset slot_array_end_after = PAGE_SIZE - sizeof(SlotData) * (hdr->m_nslots + 1);
        FieldOffset available_space = MAXALIGN_DOWN(slot_array_end_after) - hdr->m_fs_begin;
        bool would_fit = (aligned_reclen <= available_space);
        
        FieldOffset data_end_after = hdr->m_fs_begin + aligned_reclen;
        FieldOffset slot_start_after = slot_array_end_after;
        FieldOffset used_space_after = data_end_after + (PAGE_SIZE - slot_start_after);
        double fill_ratio_after = (double)used_space_after / PAGE_SIZE;
        
        if (current_page.GetRecordCount() > 0 && 
            (!would_fit || fill_ratio_after > 0.80)) {
            
            // Allocate and save current page
            PageNumber cur_pid = vfile->AllocatePage();
            
            // Set prev pointer before writing
            BTreePageHeaderData* cur_btree_hdr = 
                reinterpret_cast<BTreePageHeaderData*>(current_page.GetUserData());
            cur_btree_hdr->m_prev_pid = prev_leaf_pid;
            
            // If there's a prev page, update its next pointer and write it
            if (prev_leaf_pid != INVALID_PID) {
                BTreePageHeaderData* prev_btree_hdr = 
                    reinterpret_cast<BTreePageHeaderData*>(
                        VarlenDataPage(prev_page_buf).GetUserData());
                prev_btree_hdr->m_next_pid = cur_pid;
                write_page(prev_leaf_pid, prev_page_buf);
            }
            
            leaf_pages.push_back(cur_pid);
            
            // Current becomes prev (save buffer for next pointer update)
            memcpy(prev_page_buf, page_buf, PAGE_SIZE);
            prev_leaf_pid = cur_pid;
            
            // Start new leaf page
            BTreePageHeaderData::Initialize(page_buf, BTREE_PAGE_ISLEAF, INVALID_PID, INVALID_PID);
            current_page = VarlenDataPage(page_buf);
        }
        
        Record rec;
        rec.GetData() = const_cast<char*>(rec_data);
        rec.GetLength() = reclen;
        bool success = current_page.InsertRecordAt(current_page.GetMaxSlotId() + 1, rec);
        ASSERT(success && rec.GetRecordId().sid != INVALID_SID);
    }
    
    // Flush last leaf page if non-empty
    if (current_page.GetMaxSlotId() >= current_page.GetMinSlotId()) {
        PageNumber cur_pid = vfile->AllocatePage();
        
        BTreePageHeaderData* cur_btree_hdr = 
            reinterpret_cast<BTreePageHeaderData*>(current_page.GetUserData());
        cur_btree_hdr->m_prev_pid = prev_leaf_pid;
        
        if (prev_leaf_pid != INVALID_PID) {
            BTreePageHeaderData* prev_btree_hdr = 
                reinterpret_cast<BTreePageHeaderData*>(
                    VarlenDataPage(prev_page_buf).GetUserData());
            prev_btree_hdr->m_next_pid = cur_pid;
            write_page(prev_leaf_pid, prev_page_buf);
        }
        
        leaf_pages.push_back(cur_pid);
        write_page(cur_pid, page_buf);
    }
    
    sorted_iter->EndScan();
    
    // If no leaf pages, we have an empty index
    if (leaf_pages.empty()) {
        return;
    }
    
    // Step 3: Build internal levels bottom-up with SINGLE-PASS sibling pointers
    std::vector<PageNumber> current_level = leaf_pages;
    bool is_root_level = (current_level.size() == 1);
    
    // Reusable buffers
    char internal_rec_buf[PAGE_SIZE];
    char child_buf[PAGE_SIZE];
    char parent_prev_buf[PAGE_SIZE];
    
    // Helper to read page via buffer manager
    auto read_page = [fid](PageNumber pid, char* buf) {
        char* buf_ptr;
        ScopedBufferId bufid = g_bufman->PinPage(pid, &buf_ptr, fid);
        memcpy(buf, buf_ptr, PAGE_SIZE);
    };
    
    // Helper to get parent header
    auto get_parent_header = [&page_buf]() -> VarlenDataPageHeader* {
        return reinterpret_cast<VarlenDataPageHeader*>(page_buf);
    };
    
    while (!is_root_level) {
        std::vector<PageNumber> parent_level;
        PageNumber prev_parent_pid = INVALID_PID;
        
        // Initialize first parent page in page_buf
        BTreePageHeaderData::Initialize(page_buf, 0, INVALID_PID, INVALID_PID);
        VarlenDataPage parent_page(page_buf);
        
        for (size_t i = 0; i < current_level.size(); ++i) {
            // Read child page to get separator key
            read_page(current_level[i], child_buf);
            VarlenDataPage child_page(child_buf);
            
            bool is_first_child_in_page = (parent_page.GetRecordCount() == 0);
            
            // Create internal record
            BTreeInternalRecordHeaderData* internal_hdr = 
                reinterpret_cast<BTreeInternalRecordHeaderData*>(internal_rec_buf);
            internal_hdr->m_child_pid = current_level[i];
            internal_hdr->m_reserved = 0;
            
            FieldOffset sep_reclen;
            if (is_first_child_in_page) {
                internal_hdr->m_heap_recid = RecordId();
                sep_reclen = BTreeInternalRecordHeaderSize;
            } else {
                SlotId min_slot = child_page.GetMinSlotId();
                FieldOffset child_reclen;
                const char* child_rec = child_page.GetRecordBuffer(min_slot, &child_reclen);
                
                // Check if leaf or internal record
                BTreePageHeaderData* child_btree_hdr = 
                    reinterpret_cast<BTreePageHeaderData*>(child_page.GetUserData());
                if (child_btree_hdr->m_flags & BTREE_PAGE_ISLEAF) {
                    const BTreeLeafRecordHeaderData* child_leaf_hdr = 
                        reinterpret_cast<const BTreeLeafRecordHeaderData*>(child_rec);
                    internal_hdr->m_heap_recid = child_leaf_hdr->m_recid;
                    
                    const char* child_payload = child_rec + BTreeLeafRecordHeaderSize;
                    FieldOffset payload_len = child_reclen - BTreeLeafRecordHeaderSize;
                    memcpy(internal_rec_buf + BTreeInternalRecordHeaderSize, child_payload, payload_len);
                    sep_reclen = BTreeInternalRecordHeaderSize + payload_len;
                } else {
                    const BTreeInternalRecordHeaderData* child_internal_hdr = 
                        reinterpret_cast<const BTreeInternalRecordHeaderData*>(child_rec);
                    internal_hdr->m_heap_recid = child_internal_hdr->m_heap_recid;
                    
                    const char* child_payload = child_rec + BTreeInternalRecordHeaderSize;
                    FieldOffset payload_len = child_reclen - BTreeInternalRecordHeaderSize;
                    memcpy(internal_rec_buf + BTreeInternalRecordHeaderSize, child_payload, payload_len);
                    sep_reclen = BTreeInternalRecordHeaderSize + payload_len;
                }
            }
            
            // Check if adding this record would exceed target load factor
            VarlenDataPageHeader* parent_hdr = get_parent_header();
            FieldOffset aligned_reclen = MAXALIGN(sep_reclen);
            
            FieldOffset slot_array_end_after = PAGE_SIZE - sizeof(SlotData) * (parent_hdr->m_nslots + 1);
            FieldOffset available_space = MAXALIGN_DOWN(slot_array_end_after) - parent_hdr->m_fs_begin;
            bool would_fit = (aligned_reclen <= available_space);
            
            FieldOffset data_end_after = parent_hdr->m_fs_begin + aligned_reclen;
            FieldOffset slot_start_after = slot_array_end_after;
            FieldOffset used_space_after = data_end_after + (PAGE_SIZE - slot_start_after);
            double fill_ratio_after = (double)used_space_after / PAGE_SIZE;
            
            if (parent_page.GetRecordCount() > 0 && 
                (!would_fit || fill_ratio_after > 0.80)) {
                
                // Allocate and save current parent page
                PageNumber cur_parent_pid = vfile->AllocatePage();
                
                // Set prev pointer
                BTreePageHeaderData* cur_btree_hdr = 
                    reinterpret_cast<BTreePageHeaderData*>(parent_page.GetUserData());
                cur_btree_hdr->m_prev_pid = prev_parent_pid;
                
                // Update prev page's next pointer if exists
                if (prev_parent_pid != INVALID_PID) {
                    BTreePageHeaderData* prev_btree_hdr = 
                        reinterpret_cast<BTreePageHeaderData*>(
                            VarlenDataPage(parent_prev_buf).GetUserData());
                    prev_btree_hdr->m_next_pid = cur_parent_pid;
                    write_page(prev_parent_pid, parent_prev_buf);
                }
                
                parent_level.push_back(cur_parent_pid);
                
                // Current becomes prev
                memcpy(parent_prev_buf, page_buf, PAGE_SIZE);
                prev_parent_pid = cur_parent_pid;
                
                // Start new parent page
                BTreePageHeaderData::Initialize(page_buf, 0, INVALID_PID, INVALID_PID);
                parent_page = VarlenDataPage(page_buf);
                
                // Recreate record with empty separator
                internal_hdr->m_child_pid = current_level[i];
                internal_hdr->m_reserved = 0;
                internal_hdr->m_heap_recid = RecordId();
                sep_reclen = BTreeInternalRecordHeaderSize;
            }
            
            // Insert internal record
            Record rec;
            rec.GetData() = internal_rec_buf;
            rec.GetLength() = sep_reclen;
            bool success = parent_page.InsertRecordAt(parent_page.GetMaxSlotId() + 1, rec);
            ASSERT(success && rec.GetRecordId().sid != INVALID_SID);
        }
        
        // Flush last parent page
        PageNumber cur_parent_pid = vfile->AllocatePage();
        
        BTreePageHeaderData* cur_btree_hdr = 
            reinterpret_cast<BTreePageHeaderData*>(parent_page.GetUserData());
        cur_btree_hdr->m_prev_pid = prev_parent_pid;
        
        if (prev_parent_pid != INVALID_PID) {
            BTreePageHeaderData* prev_btree_hdr = 
                reinterpret_cast<BTreePageHeaderData*>(
                    VarlenDataPage(parent_prev_buf).GetUserData());
            prev_btree_hdr->m_next_pid = cur_parent_pid;
            write_page(prev_parent_pid, parent_prev_buf);
        }
        
        parent_level.push_back(cur_parent_pid);
        write_page(cur_parent_pid, page_buf);
        
        current_level = std::move(parent_level);
        is_root_level = (current_level.size() == 1);
    }
    
    // Step 4: Mark root page and update meta page
    ASSERT(current_level.size() == 1);
    PageNumber root_pid = current_level[0];
    
    // Mark as root
    {
        char* root_buf_ptr;
        ScopedBufferId root_bufid = g_bufman->PinPage(root_pid, &root_buf_ptr, fid);
        BTreePageHeaderData* root_hdr = 
            reinterpret_cast<BTreePageHeaderData*>(
                VarlenDataPage(root_buf_ptr).GetUserData());
        root_hdr->m_flags |= BTREE_PAGE_ISROOT;
        g_bufman->MarkDirty(root_bufid);
    }
    
    // Update meta page
    PageNumber meta_pid = vfile->GetFirstPageNumber();
    {
        char* meta_buf_ptr;
        ScopedBufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf_ptr, fid);
        BTreeMetaPageData::Initialize(meta_buf_ptr, root_pid);
        g_bufman->MarkDirty(meta_bufid);
    }
}

}   // namespace taco
