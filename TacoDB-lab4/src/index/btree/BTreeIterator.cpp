#include "index/btree/BTreeInternal.h"
#include "index/tuple_compare.h"
#include "storage/BufferManager.h"
#include "storage/FileManager.h"
#include "utils/builtin_funcs.h"

namespace taco {

// Helper to build comparison function arrays
static void
BuildComparisonFuncs(const IndexDesc* idxdesc,
                     std::vector<FunctionInfo>& lt_funcs,
                     std::vector<FunctionInfo>& eq_funcs) {
    FieldOffset idxncols = idxdesc->GetIndexEntry()->idxncols();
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
}

// Helper function to find the appropriate leaf page for a given key
static PageNumber
FindLeafPage(FileId fid, const IndexDesc* idxdesc, const IndexKey *key) {
    // Open the file and read meta page to get root
    std::unique_ptr<File> vfile = g_fileman->Open(fid);
    
    // Get the first page (meta page) of the file
    PageNumber meta_pid = vfile->GetFirstPageNumber();
    char* meta_buf;
    ScopedBufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf, fid);
    BTreeMetaPageData* meta = reinterpret_cast<BTreeMetaPageData*>(meta_buf);
    PageNumber current_pid = meta->m_root_pid;
    g_bufman->UnpinPage(meta_bufid);
    
    // Navigate down the tree
    while (true) {
        char* page_buf;
        ScopedBufferId bufid = g_bufman->PinPage(current_pid, &page_buf, fid);
        VarlenDataPage page(page_buf);
        BTreePageHeaderData* hdr = reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
        
        if (hdr->IsLeafPage()) {
            g_bufman->UnpinPage(bufid);
            return current_pid;
        }
        
        // Internal node - binary search for appropriate child
        bool isleaf = false;
        SlotId minslot = page.GetMinSlotId();
        SlotId maxslot = page.GetMaxSlotId();
        
        PageNumber next_pid;
        
        // If no key specified or empty page, take first child
        if (key == nullptr || minslot > maxslot) {
            FieldOffset reclen;
            const char* rec = page.GetRecordBuffer(minslot, &reclen);
            BTreeInternalRecordHeaderData* irec = (BTreeInternalRecordHeaderData*)rec;
            next_pid = irec->m_child_pid;
            g_bufman->UnpinPage(bufid);
            current_pid = next_pid;
            continue;
        }
        
        // Binary search for the right child pointer
        SlotId left = minslot + 1;  // Skip first sentinel record
        SlotId right = maxslot;
        SlotId result_slot = minslot;
        
        const Schema* key_schema = idxdesc->GetKeySchema();
        std::vector<FunctionInfo> lt_funcs, eq_funcs;
        BuildComparisonFuncs(idxdesc, lt_funcs, eq_funcs);
        
        while (left <= right) {
            SlotId mid = left + (right - left) / 2;
            FieldOffset reclen;
            const char* rec = page.GetRecordBuffer(mid, &reclen);
            const char* payload = BTreeRecordGetPayload(rec, isleaf);
            
            int cmp = TupleCompare(key, payload, key_schema, lt_funcs.data(), eq_funcs.data());
            
            // Handle partial key - if key is prefix, consider it less than full key
            if (cmp == 0 && key->GetNumKeys() < key_schema->GetNumFields()) {
                cmp = -1;
            }
            
            if (cmp < 0) {
                right = mid - 1;
            } else {
                result_slot = mid;
                left = mid + 1;
            }
        }
        
        // Get child pointer from result slot
        FieldOffset reclen;
        const char* rec = page.GetRecordBuffer(result_slot, &reclen);
        BTreeInternalRecordHeaderData* irec = (BTreeInternalRecordHeaderData*)rec;
        next_pid = irec->m_child_pid;
        
        g_bufman->UnpinPage(bufid);
        current_pid = next_pid;
    }
}

std::unique_ptr<Index::Iterator>
BTree::StartScan(const IndexKey *lower,
                 bool lower_isstrict,
                 const IndexKey *upper,
                 bool upper_isstrict) {
    return std::unique_ptr<Index::Iterator>(
        new Iterator(this, lower, lower_isstrict, upper, upper_isstrict));
}

BTree::Iterator::Iterator(BTree* btree,
                          const IndexKey *lower,
                          bool lower_isstrict,
                          const IndexKey *upper,
                          bool upper_isstrict)
: Index::Iterator(btree)
, m_lower(lower)
, m_lower_isstrict(lower_isstrict)
, m_upper(upper)
, m_upper_isstrict(upper_isstrict)
, m_fid(btree->GetIndexDesc()->GetIndexEntry()->idxfid())
, m_current_pid(INVALID_PID)
, m_current_slotid(INVALID_SID)
, m_current_bufid(INVALID_BUFID)
, m_current_page_buf(nullptr)
, m_is_valid(false)
, m_scan_ended(false)
{
    BTree* bt = GetIndexAs<BTree>();
    const IndexDesc* idxdesc = bt->GetIndexDesc();
    
    // Find the starting leaf page
    if (lower == nullptr) {
        // Start from the leftmost leaf - find root and navigate left
        std::unique_ptr<File> vfile = g_fileman->Open(m_fid);
        PageNumber meta_pid = vfile->GetFirstPageNumber();
        
        char* meta_buf;
        BufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf, m_fid);
        BTreeMetaPageData* meta = reinterpret_cast<BTreeMetaPageData*>(meta_buf);
        PageNumber current_pid = meta->m_root_pid;
        g_bufman->UnpinPage(meta_bufid);
        
        // Navigate to leftmost leaf
        while (true) {
            char* page_buf;
            BufferId bufid = g_bufman->PinPage(current_pid, &page_buf, m_fid);
            VarlenDataPage page(page_buf);
            BTreePageHeaderData* hdr = reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
            
            if (hdr->IsLeafPage()) {
                SlotId minslot = page.GetMinSlotId();
                m_current_pid = current_pid;
                m_current_slotid = minslot - 1; // Will be incremented in Next()
                m_current_bufid = bufid;
                m_current_page_buf = page_buf;
                // Don't unpin - we keep the page pinned
                break;
            }
            
            // Get first child
            FieldOffset reclen;
            const char* rec = page.GetRecordBuffer(page.GetMinSlotId(), &reclen);
            BTreeInternalRecordHeaderData* irec = (BTreeInternalRecordHeaderData*)rec;
            PageNumber next_pid = irec->m_child_pid;
            g_bufman->UnpinPage(bufid);
            current_pid = next_pid;
        }
    } else {
        // Find leaf page containing lower bound
        m_current_pid = FindLeafPage(m_fid, idxdesc, lower);
        
        // Pin the leaf page and search for starting position
        m_current_bufid = g_bufman->PinPage(m_current_pid, &m_current_page_buf, m_fid);
        VarlenDataPage page(m_current_page_buf);
        SlotId minslot = page.GetMinSlotId();
        SlotId maxslot = page.GetMaxSlotId();
        
        const Schema* key_schema = idxdesc->GetKeySchema();
        std::vector<FunctionInfo> lt_funcs, eq_funcs;
        BuildComparisonFuncs(idxdesc, lt_funcs, eq_funcs);
        
        m_current_slotid = minslot - 1;
        bool found_position = false;
        
        for (SlotId sid = minslot; sid <= maxslot; sid++) {
            if (!page.IsOccupied(sid)) continue;
            
            FieldOffset reclen;
            const char* rec = page.GetRecordBuffer(sid, &reclen);
            const char* payload = BTreeRecordGetPayload(rec, true);
            
            int cmp = TupleCompare(lower, payload, key_schema, lt_funcs.data(), eq_funcs.data());
            
            // Handle partial key matching
            bool key_matches = (cmp == 0);
            bool key_is_prefix = (lower->GetNumKeys() < key_schema->GetNumFields());
            
            if (cmp < 0 || (key_matches && (!lower_isstrict || key_is_prefix))) {
                // Found the position: key <= record (or key == record prefix)
                m_current_slotid = sid - 1; // Will be incremented in Next()
                found_position = true;
                break;
            }
        }
        
        // If we didn't find a position, it means the search key is greater than
        // all records on this page. We should scan from the end to check if there's
        // a next page, but if this is the last page or the key doesn't exist,
        // the scan will be empty.
        if (!found_position) {
            // Position at the last slot so Next() will move to the next page
            m_current_slotid = maxslot;
        }
        // Keep the page pinned
    }
}

void
BTree::Iterator::UnpinCurrentPage() {
    if (m_current_bufid != INVALID_BUFID) {
        g_bufman->UnpinPage(m_current_bufid);
        m_current_bufid = INVALID_BUFID;
    }
}

bool
BTree::Iterator::CheckUpperBound(const char* key_payload, RecordId recid) {
    if (m_upper == nullptr) {
        return true; // No upper bound
    }
    
    BTree* bt = GetIndexAs<BTree>();
    const IndexDesc* idxdesc = bt->GetIndexDesc();
    const Schema* key_schema = idxdesc->GetKeySchema();
    std::vector<FunctionInfo> lt_funcs, eq_funcs;
    BuildComparisonFuncs(idxdesc, lt_funcs, eq_funcs);
    
    int cmp = TupleCompare(m_upper, key_payload, key_schema, lt_funcs.data(), eq_funcs.data());
    
    bool key_matches = (cmp == 0);
    bool key_is_prefix = (m_upper->GetNumKeys() < key_schema->GetNumFields());
    
    if (cmp > 0) {
        return true; // key < upper
    } else if (key_matches && key_is_prefix) {
        return true; // Prefix match means key could be <= upper
    } else if (key_matches && !m_upper_isstrict) {
        return true; // key == upper and upper is inclusive
    }
    
    return false;
}

bool
BTree::Iterator::Next() {
    if (m_scan_ended) {
        return false;
    }
    
    while (true) {
        if (m_current_pid == INVALID_PID) {
            m_scan_ended = true;
            m_is_valid = false;
            return false;
        }
        
        // Get the current page (already pinned)
        ASSERT(m_current_bufid != INVALID_BUFID);
        ASSERT(m_current_page_buf != nullptr);
        VarlenDataPage page(m_current_page_buf);
        
        // Move to next slot
        m_current_slotid++;
        
        // Check if we've exhausted current page
        if (m_current_slotid > page.GetMaxSlotId()) {
            // Move to next page
            BTreePageHeaderData* hdr = reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
            PageNumber next_pid = hdr->m_next_pid;
            
            // Unpin current page
            UnpinCurrentPage();
            
            m_current_pid = next_pid;
            if (m_current_pid == INVALID_PID) {
                m_scan_ended = true;
                m_is_valid = false;
                return false;
            }
            
            // Pin next page
            m_current_bufid = g_bufman->PinPage(m_current_pid, &m_current_page_buf, m_fid);
            VarlenDataPage next_page(m_current_page_buf);
            m_current_slotid = next_page.GetMinSlotId();
            
            // Check if this slot is valid
            if (!next_page.IsOccupied(m_current_slotid)) {
                continue;
            }
            
            // Get the record
            FieldOffset reclen;
            const char* rec = next_page.GetRecordBuffer(m_current_slotid, &reclen);
            const char* payload = BTreeRecordGetPayload(rec, true);
            const RecordId& recid = BTreeRecordGetHeapRecordId(rec, true);
            
            // Check upper bound
            if (!CheckUpperBound(payload, recid)) {
                UnpinCurrentPage();
                m_scan_ended = true;
                m_is_valid = false;
                return false;
            }
            
            // Found valid record
            FieldOffset payloadlen = reclen - BTreeLeafRecordHeaderSize;
            m_current_record = Record(payload, payloadlen);
            m_current_record.GetRecordId() = recid;
            m_is_valid = true;
            return true;
        }
        
        // Check if slot is occupied
        if (!page.IsOccupied(m_current_slotid)) {
            continue;
        }
        
        // Get the record
        FieldOffset reclen;
        const char* rec = page.GetRecordBuffer(m_current_slotid, &reclen);
        const char* payload = BTreeRecordGetPayload(rec, true);
        const RecordId& recid = BTreeRecordGetHeapRecordId(rec, true);
        
        // Check upper bound
        if (!CheckUpperBound(payload, recid)) {
            UnpinCurrentPage();
            m_scan_ended = true;
            m_is_valid = false;
            return false;
        }
        
        // Found valid record
        FieldOffset payloadlen = reclen - BTreeLeafRecordHeaderSize;
        m_current_record = Record(payload, payloadlen);
        m_current_record.GetRecordId() = recid;
        m_is_valid = true;
        return true;
    }
}

bool
BTree::Iterator::IsAtValidItem() {
    return m_is_valid;
}

const Record&
BTree::Iterator::GetCurrentItem() {
    return m_current_record;
}

RecordId
BTree::Iterator::GetCurrentRecordId() {
    return m_current_record.GetRecordId();
}

void
BTree::Iterator::EndScan() {
    UnpinCurrentPage();
    m_scan_ended = true;
    m_is_valid = false;
}

}   // namespace taco

