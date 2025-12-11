#include "storage/Table.h"

#include "storage/BufferManager.h"
#include "storage/FileManager.h"
#include "storage/VarlenDataPage.h"
#include "dbmain/Database.h" 

namespace taco {

void
Table::Initialize(const TableDesc *tabdesc) {
    // Initialize an empty heap file for this table
    ASSERT(tabdesc != nullptr);
    
    // For heap files, initialization might just mean ensuring the table descriptor
    // is valid. The actual file creation might be handled by the FileManager
    // when first accessed, or we might not need explicit file creation.
    
    // Verify that required fields are set
    ASSERT(tabdesc->GetTableEntry() != nullptr);
    ASSERT(tabdesc->GetTableEntry()->tabfid() != INVALID_FID);
    
    // No explicit file creation needed - files are created lazily by FileManager
}

std::unique_ptr<Table>
Table::Create(std::shared_ptr<const TableDesc> tabdesc) {
    // Hint: construct all private members that may fail here and only pass the
    // successfully constructed objects to the constructor
    // Validate input parameters
    ASSERT(tabdesc != nullptr);
    ASSERT(tabdesc->GetTableEntry() != nullptr);
    
    return absl::WrapUnique(new Table(std::move(tabdesc)));
}

Table::Table(std::shared_ptr<const TableDesc> tabdesc):
    m_tabdesc(std::move(tabdesc)),
    m_file(nullptr) {
}

Table::~Table() {
    if (m_file) {
        m_file->Close();
        m_file.reset();
    }
}

File* Table::GetFile() const {
    if (!m_file) {
        FileId fid = m_tabdesc->GetTableEntry()->tabfid();
        m_file = g_fileman->Open(fid);
    }
    return m_file.get();
}

void
Table::InsertRecord(Record& rec) {
    File* file = GetFile();
    ASSERT(file != nullptr);
    
    // Try to find a page with enough space, starting from the last page
    PageNumber last_page_num = file->GetLastPageNumber();
    
    if (last_page_num != INVALID_PID) {
        // Try to insert on the last page first
        char* page_data;
        BufferId bufid = g_bufman->PinPage(last_page_num, &page_data);
        
        VarlenDataPage page(page_data);

        // Check if this page is properly initialized as a VarlenDataPage
        bool page_needs_init = !VarlenDataPage::IsPageInitialized(page_data);
        if (page_needs_init) {
            //printf("DEBUG Table: page %u needs initialization\n", last_page_num);
            // Initialize the page as a VarlenDataPage
            VarlenDataPage::InitializePage(page_data, 0);
            // Recreate the page object with initialized data
            page = VarlenDataPage(page_data);
        }
        
        // Check if this page is corrupted
        // by checking if the record count makes sense
        SlotId record_count = page.GetRecordCount();
        SlotId max_slot = page.GetMaxSlotId();
        
        // If the page looks corrupted (record count > 0 but max_slot is invalid),
        // skip this page and create a new one
        bool page_looks_corrupted = (record_count > 0 && max_slot == INVALID_SID);
        
        if (!page_looks_corrupted && page.InsertRecord(rec)) {
            // Set the page number in the record ID
            rec.GetRecordId().pid = last_page_num;
            
            //printf("DEBUG Table: inserted record into existing page %u\n", last_page_num);
            
            g_bufman->MarkDirty(bufid);
            g_bufman->UnpinPage(bufid);
            return;
        }
        
        //printf("DEBUG Table: could not insert into existing page %u (corrupted=%d)\n", last_page_num, page_looks_corrupted);
        
        g_bufman->UnpinPage(bufid);
    }
    
    // Need to create a new page
    PageNumber new_page_num = file->AllocatePage();
    char* page_data;
    BufferId bufid = g_bufman->PinPage(new_page_num, &page_data);
    
    
    
    // Initialize the new page
    VarlenDataPage::InitializePage(page_data, 0);
    VarlenDataPage page(page_data);
    
    
    
    // Insert the record
    bool success = page.InsertRecord(rec);
    if (!success) {
        // Record doesn't fit, even on a fresh page
        g_bufman->UnpinPage(bufid);
        LOG(kError, "record is too large to fit on any page");
    }
    
    // Set the page number in the record ID (slot ID should already be set by VarlenDataPage)
    rec.GetRecordId().pid = new_page_num;
    
    g_bufman->MarkDirty(bufid);
    g_bufman->UnpinPage(bufid);
}

void Table::EraseRecord(RecordId rid) {
    File* file = GetFile();
    ASSERT(file != nullptr);

    // Pin the target page with RAII for automatic unpinning
    char* page_data = nullptr;
    ScopedBufferId bufid(g_bufman->PinPage(rid.pid, &page_data));

    // Ensure the record belongs to this table/file
    PageHeaderData* ph = reinterpret_cast<PageHeaderData*>(page_data);
    FileId expected_fid = m_tabdesc->GetTableEntry()->tabfid();
    if (ph->GetFileId() != expected_fid) {
        LOG(kError, "record does not belong to this table: rid.pid=" PAGENUMBER_FORMAT
                    ", page.fid=" FILEID_FORMAT ", expected fid=" FILEID_FORMAT,
                    rid.pid, ph->GetFileId(), expected_fid);
        return;  // ScopedBufferId will auto-unpin
    }

    VarlenDataPage page(page_data);

    // Try to erase the record
    bool erased = page.EraseRecord(rid.sid);
    if (!erased) {
        LOG(kError, "record not found for erase: pid=" PAGENUMBER_FORMAT ", sid=" SLOTID_FORMAT,
            rid.pid, rid.sid);
        return;  // ScopedBufferId will auto-unpin
    }

    // If page becomes empty, free it; otherwise, mark dirty and unpin
    if (page.GetRecordCount() == 0) {
        // Release the ScopedBufferId to transfer ownership to FreePage
        BufferId raw_bufid = bufid.Release();
        // Return the page to the file manager (FreePage will unpin the buffer)
        file->FreePage(raw_bufid);
    } else {
        // Page still has records, mark it dirty
        g_bufman->MarkDirty(bufid);
        // ScopedBufferId will auto-unpin
    }
}


void Table::UpdateRecord(RecordId rid, Record &rec) {
    File* file = GetFile();
    ASSERT(file != nullptr);

    // Pin the original page containing the record
    char* page_data = nullptr;
    BufferId bufid = g_bufman->PinPage(rid.pid, &page_data);

    // Ensure the record belongs to this table/file
    PageHeaderData* ph = reinterpret_cast<PageHeaderData*>(page_data);
    FileId expected_fid = m_tabdesc->GetTableEntry()->tabfid();
    if (ph->GetFileId() != expected_fid) {
        g_bufman->UnpinPage(bufid);
        LOG(kError, "record does not belong to this table: rid.pid=" PAGENUMBER_FORMAT
                    ", page.fid=" FILEID_FORMAT ", expected fid=" FILEID_FORMAT,
                    rid.pid, ph->GetFileId(), expected_fid);
    }

    VarlenDataPage page(page_data);

    // Attempt in-place or same-page update first
    bool ok = page.UpdateRecord(rid.sid, rec);
    if (!ok) {
        // New record is too large to fit even on an empty page
        g_bufman->UnpinPage(bufid);
        LOG(kError, "update failed: new record too large to fit on any page");
    }

    if (rec.GetRecordId().sid == INVALID_SID) {
        // The record was erased from this page as part of update; possibly page empty now
        bool page_empty = (page.GetRecordCount() == 0);

        if (page_empty) {
            // Free the now-empty page (drops the pin)
            file->FreePage(bufid);
        } else {
            // Page still has data; mark dirty and unpin our extra pin
            g_bufman->MarkDirty(bufid);
            g_bufman->UnpinPage(bufid);
        }

        // Re-insert the updated record somewhere in the table
        InsertRecord(rec);
        // rec.GetRecordId() is now set by InsertRecord
        return;
    }

    // In-place update succeeded. Ensure pid is preserved.
    rec.GetRecordId().pid = rid.pid;

    // Mark page dirty and unpin
    g_bufman->MarkDirty(bufid);
    g_bufman->UnpinPage(bufid);
}

Table::Iterator
Table::StartScan() {
    return Iterator(this, RecordId(INVALID_PID, INVALID_SID));
}

Table::Iterator
Table::StartScanFrom(RecordId rid) {
    return Iterator(this, rid);
}

Table::Iterator::Iterator(Table* tbl, RecordId rid):
    m_table(tbl),
    m_cur_record(),
    m_pinned_bufid(),
    m_current_page(INVALID_PID),
    m_current_slot(INVALID_SID) {
    
    if (!tbl) {
        return; // Invalid iterator
    }
    
    File* file = tbl->GetFile();
    if (!file) {
        m_table = nullptr;
        return;
    }
    
    // Start scanning from the beginning or from the specified record
    if (rid.pid == INVALID_PID) {
        // Start from beginning
        m_current_page = file->GetFirstPageNumber();
        m_current_slot = 0; // Will be incremented in Next() to start at slot 1
    } else {
        // Start from specified record
        m_current_page = rid.pid;
        m_current_slot = rid.sid - 1; // Will be incremented in Next()
    }
    
    if (m_current_page == INVALID_PID) {
        // Empty file
        m_table = nullptr;
        return;
    }
}

bool
Table::Iterator::Next() {
    if (!m_table) {
        return false;
    }
    
    // Release previous page pin if any
    if (m_pinned_bufid.IsValid()) {
        m_pinned_bufid.Reset();
    }

    File* file = m_table->GetFile();
    if (!file) {
        return false;
    }
    
    while (m_current_page != INVALID_PID) {
        // Pin the current page
        char* page_data;
        BufferId bufid = g_bufman->PinPage(m_current_page, &page_data);
        VarlenDataPage page(page_data);
        
        // Advance to next slot first
        m_current_slot++;
        
        // Get max slot ID to determine iteration range (cache for this page)
        SlotId max_slot = page.GetMaxSlotId();
        
        // Check if current slot is within valid range and occupied
        if (max_slot != INVALID_SID && m_current_slot <= max_slot) {
            if (page.IsOccupied(m_current_slot)) {
                // Found occupied slot - get the record
                try {
                    FieldOffset rec_len;
                    const char* rec_data = page.GetRecordBuffer(m_current_slot, &rec_len);
                    
                    // Update record with data and ID
                    m_cur_record.GetData() = rec_data;
                    m_cur_record.GetLength() = rec_len;
                    m_cur_record.GetRecordId() = RecordId(m_current_page, m_current_slot);
                    
                    // Keep this page pinned
                    m_pinned_bufid = ScopedBufferId(bufid);
                    return true;
                } catch (...) {
                    // Exception during record access - unpin and continue to next slot
                    g_bufman->UnpinPage(bufid);
                    continue;
                }
            }
        }
        
        // Check if we should try next slot on same page
        if (max_slot != INVALID_SID && m_current_slot < max_slot) {
            // Try next slot on same page
            g_bufman->UnpinPage(bufid);
            continue;
        }
        
        // No more records on this page, move to next page
        PageHeaderData* header = reinterpret_cast<PageHeaderData*>(page_data);
        PageNumber next_page = header->GetNextPageNumber();
        
        g_bufman->UnpinPage(bufid);
        
        m_current_page = next_page;
        m_current_slot = 0; // Start from first slot on next page (will be incremented to 1)
    }
    
    // No more records
    m_cur_record.Clear();
    m_pinned_bufid.Reset();
    return false;
}

void
Table::Iterator::EndScan() {
    m_cur_record.Clear();
    m_pinned_bufid.Reset();
    m_current_page = INVALID_PID;
    m_current_slot = INVALID_SID;
    m_table = nullptr;
}

}   // namespace taco
