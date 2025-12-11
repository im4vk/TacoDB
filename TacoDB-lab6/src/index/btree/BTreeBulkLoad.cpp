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
    // ScopedBufferId auto-unpins when it goes out of scope
    auto read_page = [fid](PageNumber pid, char* buf) {
        char* buf_ptr;
        ScopedBufferId bufid = g_bufman->PinPage(pid, &buf_ptr, fid);
        memcpy(buf, buf_ptr, PAGE_SIZE);
        // ScopedBufferId will auto-unpin
    };
    
    auto write_page = [fid](PageNumber pid, const char* buf) {
        char* buf_ptr;
        ScopedBufferId bufid = g_bufman->PinPage(pid, &buf_ptr, fid);
        // Don't copy PageHeaderData - it's already correct in buf_ptr from page allocation
        // The local buffer's PageHeaderData is uninitialized garbage
        // Only copy the VarlenDataPageHeader fields after PageHeaderData
        memcpy(buf_ptr + sizeof(PageHeaderData), buf + sizeof(PageHeaderData),
               PAGE_SIZE - sizeof(PageHeaderData));
        g_bufman->MarkDirty(bufid);
        // ScopedBufferId will auto-unpin
    };
    
    // Step 2: Build B-tree bottom-up
    // Target load factor: 80% (will be between 70-90%)
    // Strategy: Check before each insert if adding the record would exceed 80% fill
    
    // Build leaf level
    std::vector<PageNumber> leaf_pages;
    char page_buf[PAGE_SIZE];
    BTreePageHeaderData::Initialize(page_buf, BTREE_PAGE_ISLEAF, INVALID_PID, INVALID_PID);
    VarlenDataPage current_page(page_buf);
    
    // Helper to get page header
    auto get_header = [&page_buf]() -> VarlenDataPageHeader* {
        return reinterpret_cast<VarlenDataPageHeader*>(page_buf);
    };
    
    while (sorted_iter->Next()) {
        FieldOffset reclen;
        const char* rec_data = sorted_iter->GetCurrentItem(reclen);
        
        // Calculate space needed for this record (match InsertRecordAt logic exactly)
        FieldOffset aligned_reclen = MAXALIGN(reclen);
        
        // Get current page state
        VarlenDataPageHeader* hdr = get_header();
        
        // Calculate available space EXACTLY as InsertRecordAt does
        // When we insert, we'll need one more slot
        FieldOffset slot_array_end_after = PAGE_SIZE - sizeof(SlotData) * (hdr->m_nslots + 1);
        FieldOffset available_space = MAXALIGN_DOWN(slot_array_end_after) - hdr->m_fs_begin;
        
        // Check if this record would fit
        bool would_fit = (aligned_reclen <= available_space);
        
        // Calculate fill ratio if we insert
        // After insert: data goes up to m_fs_begin + aligned_reclen, slots array ends at slot_array_end_after
        FieldOffset data_end_after = hdr->m_fs_begin + aligned_reclen;
        FieldOffset slot_start_after = slot_array_end_after;
        // Used space = data_end_after + (PAGE_SIZE - slot_start_after)
        FieldOffset used_space_after = data_end_after + (PAGE_SIZE - slot_start_after);
        double fill_ratio_after = (double)used_space_after / PAGE_SIZE;
        
        // Flush page if: (1) not empty, AND (2) either won't fit OR would exceed 80%
        if (current_page.GetRecordCount() > 0 && 
            (!would_fit || fill_ratio_after > 0.80)) {
            // Flush current page
            PageNumber leaf_pid = vfile->AllocatePage();
            leaf_pages.push_back(leaf_pid);
            write_page(leaf_pid, page_buf);
            
            // Start new leaf page
            BTreePageHeaderData::Initialize(page_buf, BTREE_PAGE_ISLEAF, INVALID_PID, INVALID_PID);
            current_page = VarlenDataPage(page_buf);
        }
        
        // Insert record into current page
        Record rec;
        rec.GetData() = const_cast<char*>(rec_data);
        rec.GetLength() = reclen;
        bool success = current_page.InsertRecordAt(current_page.GetMaxSlotId() + 1, rec);
        ASSERT(success && rec.GetRecordId().sid != INVALID_SID);
    }
    
    // Flush last leaf page if non-empty
    if (current_page.GetMaxSlotId() >= current_page.GetMinSlotId()) {
        PageNumber leaf_pid = vfile->AllocatePage();
        leaf_pages.push_back(leaf_pid);
        write_page(leaf_pid, page_buf);
    }
    
    sorted_iter->EndScan();
    
    // If no leaf pages, we have an empty index
    // The root was already initialized by BTree::Initialize, so just leave it as is
    if (leaf_pages.empty()) {
        return;
    }
    
    // Set up sibling pointers for leaf level
    for (size_t i = 0; i < leaf_pages.size(); ++i) {
        read_page(leaf_pages[i], page_buf);
        VarlenDataPage page(page_buf);
        BTreePageHeaderData* hdr = 
            reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
        
        if (i > 0) {
            hdr->m_prev_pid = leaf_pages[i - 1];
        }
        if (i + 1 < leaf_pages.size()) {
            hdr->m_next_pid = leaf_pages[i + 1];
        }
        write_page(leaf_pages[i], page_buf);
    }
    
    // Step 3: Build internal levels bottom-up
    std::vector<PageNumber> current_level = leaf_pages;
    bool is_root_level = (current_level.size() == 1);
    
    while (!is_root_level) {
        std::vector<PageNumber> parent_level;
        
        // Create parent pages
        BTreePageHeaderData::Initialize(page_buf, 0, INVALID_PID, INVALID_PID);
        VarlenDataPage parent_page(page_buf);
        
        for (size_t i = 0; i < current_level.size(); ++i) {
            // Read child page to get separator key
            char child_buf[PAGE_SIZE];
            read_page(current_level[i], child_buf);
            VarlenDataPage child_page(child_buf);
            
            // For first child in parent PAGE, use empty separator (negative infinity)
            // For subsequent children, use the first key of the child page
            bool is_first_child_in_page = (parent_page.GetRecordCount() == 0);
            
            // Create internal record
            char internal_rec_buf[PAGE_SIZE];
            BTreeInternalRecordHeaderData* internal_hdr = 
                reinterpret_cast<BTreeInternalRecordHeaderData*>(internal_rec_buf);
            internal_hdr->m_child_pid = current_level[i];
            internal_hdr->m_reserved = 0;
            
            FieldOffset sep_reclen;
            if (is_first_child_in_page) {
                // First child in this parent page: empty separator, undefined recid
                internal_hdr->m_heap_recid = RecordId();  // Undefined
                sep_reclen = BTreeInternalRecordHeaderSize;
            } else {
                // Copy separator key from child's first record
                SlotId min_slot = child_page.GetMinSlotId();
                FieldOffset child_reclen;
                const char* child_rec = child_page.GetRecordBuffer(min_slot, &child_reclen);
                const BTreeLeafRecordHeaderData* child_hdr = 
                    reinterpret_cast<const BTreeLeafRecordHeaderData*>(child_rec);
                internal_hdr->m_heap_recid = child_hdr->m_recid;
                
                // Copy key payload
                const char* child_payload = child_rec + BTreeLeafRecordHeaderSize;
                char* internal_payload = internal_rec_buf + BTreeInternalRecordHeaderSize;
                FieldOffset payload_len = child_reclen - BTreeLeafRecordHeaderSize;
                memcpy(internal_payload, child_payload, payload_len);
                sep_reclen = BTreeInternalRecordHeaderSize + payload_len;
            }
            
            // Check if adding this internal record would exceed target load factor
            VarlenDataPageHeader* parent_hdr = reinterpret_cast<VarlenDataPageHeader*>(page_buf);
            FieldOffset aligned_reclen = MAXALIGN(sep_reclen);
            
            // Calculate available space EXACTLY as InsertRecordAt does
            FieldOffset slot_array_end_after = PAGE_SIZE - sizeof(SlotData) * (parent_hdr->m_nslots + 1);
            FieldOffset available_space = MAXALIGN_DOWN(slot_array_end_after) - parent_hdr->m_fs_begin;
            
            // Check if this record would fit
            bool would_fit = (aligned_reclen <= available_space);
            
            // Calculate fill ratio if we insert
            FieldOffset data_end_after = parent_hdr->m_fs_begin + aligned_reclen;
            FieldOffset slot_start_after = slot_array_end_after;
            FieldOffset used_space_after = data_end_after + (PAGE_SIZE - slot_start_after);
            double fill_ratio_after = (double)used_space_after / PAGE_SIZE;
            
            if (parent_page.GetRecordCount() > 0 && 
                (!would_fit || fill_ratio_after > 0.80)) {
                // Flush current parent page
                PageNumber parent_pid = vfile->AllocatePage();
                parent_level.push_back(parent_pid);
                write_page(parent_pid, page_buf);
                
                // Start new parent page
                BTreePageHeaderData::Initialize(page_buf, 0, INVALID_PID, INVALID_PID);
                parent_page = VarlenDataPage(page_buf);
                
                // Now the parent page is empty, so this child will be the first
                // Recreate the record with empty separator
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
        PageNumber parent_pid = vfile->AllocatePage();
        parent_level.push_back(parent_pid);
        write_page(parent_pid, page_buf);
        
        // Set up sibling pointers for internal level
        for (size_t i = 0; i < parent_level.size(); ++i) {
            read_page(parent_level[i], page_buf);
            VarlenDataPage page(page_buf);
            BTreePageHeaderData* hdr = 
                reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
            
            if (i > 0) {
                hdr->m_prev_pid = parent_level[i - 1];
            }
            if (i + 1 < parent_level.size()) {
                hdr->m_next_pid = parent_level[i + 1];
            }
            write_page(parent_level[i], page_buf);
        }
        
        current_level = parent_level;
        is_root_level = (current_level.size() == 1);
    }
    
    // Step 4: Mark root page and update meta page
    ASSERT(current_level.size() == 1);
    PageNumber root_pid = current_level[0];
    
    // Mark as root
    read_page(root_pid, page_buf);
    VarlenDataPage root_page(page_buf);
    BTreePageHeaderData* root_hdr = 
        reinterpret_cast<BTreePageHeaderData*>(root_page.GetUserData());
    root_hdr->m_flags |= BTREE_PAGE_ISROOT;
    write_page(root_pid, page_buf);
    
    // Update meta page
    PageNumber meta_pid = vfile->GetFirstPageNumber();
    char meta_buf[PAGE_SIZE];
    read_page(meta_pid, meta_buf);  // Read to get PageHeaderData
    BTreeMetaPageData::Initialize(meta_buf, root_pid);
    write_page(meta_pid, meta_buf);
}

}   // namespace taco
