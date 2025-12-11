#include "index/btree/BTreeInternal.h"

#include <cstdio>
#include "catalog/CatCache.h"
#include "storage/FileManager.h"
#include "storage/BufferManager.h"
#include "utils/builtin_funcs.h"

namespace taco {

void
BTreeMetaPageData::Initialize(char *btmeta_buf, PageNumber root_pid) {
    // Initialize the meta page
    // Zero everything after PageHeaderData to avoid garbage
    memset(btmeta_buf + sizeof(PageHeaderData), 0, PAGE_SIZE - sizeof(PageHeaderData));
    
    // Set the root page number
    BTreeMetaPageData* meta = reinterpret_cast<BTreeMetaPageData*>(btmeta_buf);
    meta->m_root_pid = root_pid;
}

void
BTreePageHeaderData::Initialize(char *pagebuf,
                               uint16_t flags,
                               PageNumber prev_pid,
                               PageNumber next_pid) {
    // Initialize a B-tree page (leaf or internal)
    // VarlenDataPage::InitializePage doesn't touch PageHeaderData (m_ph member)
    VarlenDataPage::InitializePage(pagebuf, BTreePageHeaderSize);
    
    // Get the user data area and initialize the BTreePageHeaderData
    VarlenDataPage page(pagebuf);
    BTreePageHeaderData* hdr = reinterpret_cast<BTreePageHeaderData*>(page.GetUserData());
    hdr->m_flags = flags;
    hdr->m_reserved_2 = 0;
    hdr->m_prev_pid = prev_pid;
    hdr->m_next_pid = next_pid;
    hdr->m_reserved = 0;
}

void
BTree::Initialize(const IndexDesc *idxdesc) {
    // Initialize a new empty B-tree index
    // The file already has one page allocated when created. We use that as meta,
    // and allocate one more for the root.
    
    FileId fid = idxdesc->GetIndexEntry()->idxfid();
    
    std::unique_ptr<File> vfile = g_fileman->Open(fid);
    
    // Use the first page of the file as BTree meta page
    PageNumber meta_pid = vfile->GetFirstPageNumber();
    
    // Allocate the root page
    PageNumber root_pid = vfile->AllocatePage();
    
    // Use BufferManager to access pages (like Table::Initialize does)
    // ScopedBufferId auto-unpins when it goes out of scope
    {
        char* meta_buf;
        ScopedBufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf, fid);
        
        // Initialize BTree meta data
        BTreeMetaPageData::Initialize(meta_buf, root_pid);
        g_bufman->MarkDirty(meta_bufid);
        // meta_bufid will auto-unpin when leaving this scope
    }
    
    {
        // Initialize root page
        char* root_buf;
        ScopedBufferId root_bufid = g_bufman->PinPage(root_pid, &root_buf, fid);
        
        // Initialize as VarlenDataPage first
        VarlenDataPage::InitializePage(root_buf, BTreePageHeaderSize);
        
        // Then initialize B-tree specific header
        BTreePageHeaderData::Initialize(root_buf, 
                                        BTREE_PAGE_ISROOT | BTREE_PAGE_ISLEAF,
                                        INVALID_PID, 
                                        INVALID_PID);
        g_bufman->MarkDirty(root_bufid);
        // root_bufid will auto-unpin when leaving this scope
    }
    
}

std::unique_ptr<BTree>
BTree::Create(std::shared_ptr<const IndexDesc> idxdesc) {
    // Create a BTree object for an existing initialized index
    BTree* btree = new BTree(std::move(idxdesc));
    return std::unique_ptr<BTree>(btree);
}

BTree::BTree(std::shared_ptr<const IndexDesc> idxdesc)
: Index(std::move(idxdesc))
{
    // Constructor - store index descriptor
}

BTree::~BTree() {
    // Destructor - cleanup handled by base class
}

bool
BTree::InsertKey(const IndexKey *key, RecordId recid) {
    // Minimal implementation for catalog bootstrap
    // This just appends to the root leaf page (not a proper B-tree insert)
    const IndexDesc* idxdesc = GetIndexDesc();
    const Schema* key_schema = idxdesc->GetKeySchema();
    FileId fid = idxdesc->GetIndexEntry()->idxfid();
    
    std::unique_ptr<File> vfile = g_fileman->Open(fid);
    
    // Get meta page to find root
    PageNumber meta_pid = vfile->GetFirstPageNumber();
    char* meta_buf;
    ScopedBufferId meta_bufid = g_bufman->PinPage(meta_pid, &meta_buf, fid);
    BTreeMetaPageData* meta = reinterpret_cast<BTreeMetaPageData*>(meta_buf);
    PageNumber root_pid = meta->m_root_pid;
    // meta_bufid auto-unpins
    
    // Pin the root page
    char* root_buf;
    ScopedBufferId root_bufid = g_bufman->PinPage(root_pid, &root_buf, fid);
    VarlenDataPage root_page(root_buf);
    
    // Serialize the key + recid into a record
    // B-tree leaf record format: [BTreeLeafRecordHeaderData][Key Payload]
    std::vector<NullableDatumRef> key_values = key->ToNullableDatumVector();
    maxaligned_char_buf payload_buf;
    key_schema->WritePayloadToBuffer(key_values, payload_buf);
    
    // Create record buffer: header first, then payload
    maxaligned_char_buf rec_buf;
    BTreeLeafRecordHeaderData leaf_hdr;
    leaf_hdr.m_recid = recid;
    
    // Insert header at the beginning
    rec_buf.insert(rec_buf.end(), (char*)&leaf_hdr, (char*)&leaf_hdr + sizeof(leaf_hdr));
    // Pad to MAXALIGN
    while (rec_buf.size() < BTreeLeafRecordHeaderSize) {
        rec_buf.push_back(0);
    }
    // Append the payload
    rec_buf.insert(rec_buf.end(), payload_buf.begin(), payload_buf.end());
    
    Record rec(rec_buf);
    bool success = root_page.InsertRecord(rec);
    
    if (success && rec.GetRecordId().sid != INVALID_SID) {
        g_bufman->MarkDirty(root_bufid);
        return true;
    }
    
    // Page full or error
    return false;
}

bool
BTree::DeleteKey(const IndexKey *key, RecordId &recid) {
    // not required in this project
    return false;
}

}   // namespace taco

