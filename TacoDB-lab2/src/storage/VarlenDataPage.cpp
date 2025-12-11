#include "storage/VarlenDataPage.h"

#include "storage/FileManager.h"
#include <vector>
#include <algorithm>
#include <cstring>

namespace taco {

/*!
 * The page header of a variable-length record data page.
 *
 * Its layout is as follows:
 * |        header      | occupied space | free space | slot array |
 * | fixedhdr | usrdata | (maybe holes   ^            ^            ^
 *            ^         ^  in middle)    |            |            |
 *            |         |                |            |         PAGE_SIZE
 *    VarlenDataPageHeaderSize           |            |
 *                      |                |            |
 *                      |           m_fs_begin        |
 *                ph->m_ph_sz (maxaligned)            |
 *                                      PAGE_SIZE - sizeof(SlotData) * m_nslots
 *
 *
 * The slot array grows backwards (from high address to low). The slot for slot
 * `sid' can be indexed by `slot_array_end[-(int)sid]`, where `slot_array_end =
 * (SlotData*)(page_pointer + PAGE_SIZE)`.
 *
 */
struct VarlenDataPageHeader {
    //! The file manager managed page header. Do not modify.
    PageHeaderData  m_ph;

    //! The size of the header including the user data area.
    FieldOffset     m_ph_sz;

    //! The offset to the beginning of the free space.
    FieldOffset     m_fs_begin;

    /*!
     * Whether there might be some free space among the occupied space after
     * the last compaction. It can be an approximation but setting it to true
     * too aggresively may result in too many space compaction calls.
     */
    bool            m_has_hole : 1;

    // reserved
    bool            : 1;

    //! Number of items on this page.
    SlotId          m_cnt : 14;

    // reserved
    SlotId          :2;

    //! Number of slots in the slot array.
    SlotId          m_nslots : 14;
};

// max-aligned
static constexpr size_t VarlenDataPageHeaderSize =
    MAXALIGN(sizeof(VarlenDataPageHeader));

// we can manage to squeeze everything into 8 bytes after the page header.
static_assert(VarlenDataPageHeaderSize == MAXALIGN(8 + sizeof(PageHeaderData)));

/*!
 * Describes a slot. An invalid slot has an m_off == 0.
 */
struct SlotData {
    //! The offset to the record.
    FieldOffset     m_off;

    //! The length of the record.
    FieldOffset     m_len;

    constexpr bool
    IsValid() const {
        return m_off != 0;
    }
};

void
VarlenDataPage::InitializePage(char *pagebuf, FieldOffset usr_data_sz) {
    ASSERT(pagebuf != nullptr && usr_data_sz >= 0);

    // Get pointer to page header structure
    auto *ph = reinterpret_cast<VarlenDataPageHeader*>(pagebuf);

    // Calculate total header size including aligned user data
    FieldOffset total_header_size = VarlenDataPageHeaderSize;
    if (usr_data_sz > 0) {
        total_header_size = MAXALIGN(VarlenDataPageHeaderSize + usr_data_sz);
    }
    
    //printf("DEBUG InitializePage: VarlenDataPageHeaderSize=%zu, total_header_size=%u\n",VarlenDataPageHeaderSize, total_header_size);

    // Verify minimum record can fit
    FieldOffset min_space_needed = total_header_size + MAXALIGN_OF + sizeof(SlotData);
    if (min_space_needed > PAGE_SIZE) {
        LOG(kError, "not enough space on page: need %d bytes but PAGE_SIZE is %zu bytes",
            min_space_needed, PAGE_SIZE);
    }

    // Initialize header fields
    ph->m_ph_sz = total_header_size;
    ph->m_fs_begin = total_header_size; // Free space starts after header + user data
    ph->m_has_hole = false;
    ph->m_cnt = 0;
    ph->m_nslots = 0;
    
    //printf("DEBUG InitializePage: set m_ph_sz=%u, m_fs_begin=%u\n", ph->m_ph_sz, ph->m_fs_begin);

    // Note: m_ph (PageHeaderData) is left untouched as specified
}

bool
VarlenDataPage::IsPageInitialized(const char *pagebuf) {
    ASSERT(pagebuf != nullptr);
    const auto *ph = reinterpret_cast<const VarlenDataPageHeader*>(pagebuf);
    // A simple sanity check: header size must be maxaligned and within page,
    // and free space begin must be at least header size and within page.
    if (ph->m_ph_sz == 0) return false;
    if (ph->m_ph_sz % MAXALIGN_OF != 0) return false;
    if (ph->m_ph_sz > PAGE_SIZE) return false;
    if (ph->m_fs_begin < ph->m_ph_sz) return false;
    if (ph->m_fs_begin > PAGE_SIZE) return false;
    // m_nslots and m_cnt in a zeroed page would be 0; that's fine.
    return true;
}


VarlenDataPage::VarlenDataPage(char *pagebuf) :
    m_pagebuf(pagebuf) {
    ASSERT(pagebuf != nullptr);
}


char*
VarlenDataPage::GetUserData() const {
    // User data starts right after the fixed header
    return m_pagebuf + VarlenDataPageHeaderSize;
}

SlotId
VarlenDataPage::GetMaxSlotId() const {
    const auto *ph = reinterpret_cast<const VarlenDataPageHeader*>(m_pagebuf);
    
    // Return INVALID_SID if page is empty or no slots
    if (ph->m_cnt == 0 || ph->m_nslots == 0) {
        return INVALID_SID;
    }
    
    // Find the highest slot ID that is occupied
    // Slots are indexed from 1 to m_nslots
    const auto *slot_array_end = reinterpret_cast<const SlotData*>(m_pagebuf + PAGE_SIZE);
    
    for (SlotId sid = ph->m_nslots; sid >= MinSlotId; --sid) {
        const SlotData& slot = slot_array_end[-sid];  // Negative indexing from end
        if (slot.IsValid()) {
            return sid;
        }
    }
    // Should not reach here if m_cnt > 0, but return INVALID_SID to be safe
    return INVALID_SID;
}

SlotId
VarlenDataPage::GetRecordCount() const {
    const auto *ph = reinterpret_cast<const VarlenDataPageHeader*>(m_pagebuf);
    return ph->m_cnt;
}

char *
VarlenDataPage::GetRecordBuffer(SlotId sid, FieldOffset *p_len) const {
    CheckSID(sid);

    const auto *ph = reinterpret_cast<const VarlenDataPageHeader*>(m_pagebuf);
    
    // Check if sid is beyond the current slot array
    if (sid > ph->m_nslots) {
        LOG(kError, "slot " SLOTID_FORMAT " is not occupied", sid);
    }

    const auto *slot_array_end = reinterpret_cast<const SlotData*>(m_pagebuf + PAGE_SIZE);
    const SlotData& slot = slot_array_end[-sid];
    
    // Check if slot is valid
    if (!slot.IsValid()) {
        LOG(kError, "slot " SLOTID_FORMAT " is not occupied", sid);
    }

    // Set length if requested
    if (p_len != nullptr) {
        *p_len = slot.m_len;
    }

    // Return pointer to record data
    return m_pagebuf + slot.m_off;
}

bool
VarlenDataPage::IsOccupied(SlotId sid) const {
    CheckSID(sid);
    const auto *ph = reinterpret_cast<const VarlenDataPageHeader*>(m_pagebuf);
    // If sid is beyond the current slot array, it's not occupied
    if (sid > ph->m_nslots) {
        return false;
    }

    const auto *slot_array_end = reinterpret_cast<const SlotData*>(m_pagebuf + PAGE_SIZE);
    const SlotData& slot = slot_array_end[-sid];
    
    return slot.IsValid();
}

bool
VarlenDataPage::InsertRecord(Record &rec) {
    auto *ph = reinterpret_cast<VarlenDataPageHeader*>(m_pagebuf);
    FieldOffset rec_len = rec.GetLength();
    
    //printf("DEBUG InsertRecord: initial state - m_cnt=%u, m_nslots=%u, m_ph_sz=%u, m_fs_begin=%u\n", ph->m_cnt, ph->m_nslots, ph->m_ph_sz, ph->m_fs_begin);
    
    // Align record length to 8-byte boundary
    FieldOffset aligned_rec_len = MAXALIGN(rec_len);
    
    // Check if record is too large even for an empty page
    FieldOffset min_space_needed = ph->m_ph_sz + aligned_rec_len + sizeof(SlotData);
    if (min_space_needed > PAGE_SIZE) {
        rec.GetRecordId().sid = INVALID_SID;
        return false;  // Record too large
    }
    
    // Find a free slot or determine if we need a new one
    SlotId target_slot = INVALID_SID;
    auto *slot_array_end = reinterpret_cast<SlotData*>(m_pagebuf + PAGE_SIZE);
    
    // Look for an existing free slot
    for (SlotId sid = MinSlotId; sid <= ph->m_nslots; ++sid) {
        if (!slot_array_end[-sid].IsValid()) {
            target_slot = sid;
            break;
        }
    }
    
    // If no free slot found, we need a new one
    bool need_new_slot = (target_slot == INVALID_SID);
    if (need_new_slot) {
        target_slot = ph->m_nslots + 1;
    }
    
    //printf("DEBUG InsertRecord: target_slot=%u, need_new_slot=%d\n", target_slot, need_new_slot);
    
    // Calculate space needed (including potential new slot)
    FieldOffset slot_space_needed = need_new_slot ? sizeof(SlotData) : 0;
    FieldOffset total_space_needed = aligned_rec_len + slot_space_needed;
    
    // Calculate current available space
    FieldOffset current_slot_space_end = PAGE_SIZE - sizeof(SlotData) * ph->m_nslots;
    FieldOffset available_space = current_slot_space_end - ph->m_fs_begin;
    
    //printf("DEBUG InsertRecord: space check - available=%u, needed=%u\n", available_space, total_space_needed);
    
    // Try insertion without compaction first
    if (available_space >= total_space_needed) {
        // We have enough contiguous space
        FieldOffset record_offset = ph->m_fs_begin;
        
        //printf("DEBUG InsertRecord: inserting at offset=%u\n", record_offset);
        
        // Copy record data
        memcpy(m_pagebuf + record_offset, rec.GetData(), rec_len);
        
        // Update slot
        slot_array_end[-target_slot].m_off = record_offset;
        slot_array_end[-target_slot].m_len = rec_len;
        
        //printf("DEBUG InsertRecord: updated slot %u with offset=%u, len=%u\n", target_slot, record_offset, rec_len);
        
        // Update page metadata
        ph->m_fs_begin += aligned_rec_len;
        if (need_new_slot) {
            ph->m_nslots++;
            //printf("DEBUG InsertRecord: incremented m_nslots to %u\n", ph->m_nslots);
        }
        ph->m_cnt++;
        
        //printf("DEBUG InsertRecord: final state - m_cnt=%u, m_nslots=%u\n", ph->m_cnt, ph->m_nslots);
        
        // Set record's slot ID
        rec.GetRecordId().sid = target_slot;
        return true;
    }
    
    // Not enough contiguous space, try compaction if there might be holes
    if (ph->m_has_hole) {
        CompactPage();
        
        // Recalculate available space after compaction
        current_slot_space_end = PAGE_SIZE - sizeof(SlotData) * ph->m_nslots;
        available_space = current_slot_space_end - ph->m_fs_begin;
        
        if (available_space >= total_space_needed) {
            // Now we have enough space after compaction
            FieldOffset record_offset = ph->m_fs_begin;
            
            // Copy record data
            memcpy(m_pagebuf + record_offset, rec.GetData(), rec_len);
            
            // Update slot
            slot_array_end[-target_slot].m_off = record_offset;
            slot_array_end[-target_slot].m_len = rec_len;
            
            // Update page metadata
            ph->m_fs_begin += aligned_rec_len;
            if (need_new_slot) {
                ph->m_nslots++;
            }
            ph->m_cnt++;
            
            // Set record's slot ID
            rec.GetRecordId().sid = target_slot;
            return true;
        }
    }
    
    // Still not enough space - insertion failed
    rec.GetRecordId().sid = INVALID_SID;
    return false;  // Return false to indicate insertion failed
}

// Helper function for compaction (you'll need to add this to the private section of the header)
void
VarlenDataPage::CompactPage() {
    auto *ph = reinterpret_cast<VarlenDataPageHeader*>(m_pagebuf);
    auto *slot_array_end = reinterpret_cast<SlotData*>(m_pagebuf + PAGE_SIZE);
    
    if (ph->m_cnt == 0) {
        // Empty page, just reset free space
        ph->m_fs_begin = ph->m_ph_sz;
        ph->m_has_hole = false;
        return;
    }
    
    // Create a list of all valid records with their slot IDs
    struct RecordInfo {
        SlotId sid;
        FieldOffset old_offset;
        FieldOffset length;
    };
    
    std::vector<RecordInfo> records;
    records.reserve(ph->m_cnt);
    
    // Collect all valid records
    for (SlotId sid = MinSlotId; sid <= ph->m_nslots; ++sid) {
        const SlotData& slot = slot_array_end[-sid];
        if (slot.IsValid()) {
            records.push_back({sid, slot.m_off, slot.m_len});
        }
    }
    
    // Sort by current offset to maintain relative order during compaction
    std::sort(records.begin(), records.end(), 
              [](const RecordInfo& a, const RecordInfo& b) {
                  return a.old_offset < b.old_offset;
              });
    
    // Compact records by moving them to contiguous space
    FieldOffset new_offset = ph->m_ph_sz;
    
    for (const auto& record_info : records) {
        if (record_info.old_offset != new_offset) {
            // Move record data
            memmove(m_pagebuf + new_offset, 
                   m_pagebuf + record_info.old_offset, 
                   record_info.length);
            
            // Update slot to point to new location
            slot_array_end[-record_info.sid].m_off = new_offset;
        }
        
        // Advance to next aligned position
        new_offset += MAXALIGN(record_info.length);
    }
    
    // Update free space begin
    ph->m_fs_begin = new_offset;
    ph->m_has_hole = false;
}

bool
VarlenDataPage::EraseRecord(SlotId sid) {
    CheckSID(sid);
    
    auto *ph = reinterpret_cast<VarlenDataPageHeader*>(m_pagebuf);
    auto *slot_array_end = reinterpret_cast<SlotData*>(m_pagebuf + PAGE_SIZE);
    
    // Check if slot is beyond current slot array
    if (sid > ph->m_nslots) {
        return false;  // Slot doesn't exist
    }
    
    SlotData& slot = slot_array_end[-sid];
    
    // Check if slot is currently occupied
    if (!slot.IsValid()) {
        return false;  // Slot not occupied
    }
    
    // Mark slot as invalid
    slot.m_off = 0;
    slot.m_len = 0;
    
    // Decrease record count
    ph->m_cnt--;
    
    // Set hole flag since we now have a gap in the occupied space
    // (unless this was the last record at the end of free space)
    if (ph->m_cnt > 0) {
        ph->m_has_hole = true;
    }
    
    // Clean up trailing invalid slots (lazy cleanup)
    // Remove invalid slots from the end of the slot array
    while (ph->m_nslots > 0 && !slot_array_end[-ph->m_nslots].IsValid()) {
        ph->m_nslots--;
    }
    
    // If page is now empty, reset free space and clear hole flag
    if (ph->m_cnt == 0) {
        ph->m_fs_begin = ph->m_ph_sz;
        ph->m_has_hole = false;
        ph->m_nslots = 0;  // Reset slot count for empty page
    }
    
    return true;
}

bool
VarlenDataPage::UpdateRecord(SlotId sid, Record &rec) {
    CheckSID(sid);
    
    auto *ph = reinterpret_cast<VarlenDataPageHeader*>(m_pagebuf);
    auto *slot_array_end = reinterpret_cast<SlotData*>(m_pagebuf + PAGE_SIZE);
    
    // Check if slot exists and is occupied
    if (sid > ph->m_nslots || !slot_array_end[-sid].IsValid()) {
        LOG(kError, "slot " SLOTID_FORMAT " is not occupied", sid);
    }
    
    SlotData& slot = slot_array_end[-sid];
    FieldOffset old_len = slot.m_len;
    FieldOffset new_len = rec.GetLength();
    FieldOffset new_aligned_len = MAXALIGN(new_len);
    
    // Check if record is too large even for an empty page
    FieldOffset min_space_needed = ph->m_ph_sz + new_aligned_len + sizeof(SlotData);
    if (min_space_needed > PAGE_SIZE) {
        return false;  // Record too large for any page
    }
    
    // Case 1: In-place update (new record fits in old space)
    if (new_aligned_len <= MAXALIGN(old_len)) {
        // Update in place - copy new data over old data
        memcpy(m_pagebuf + slot.m_off, rec.GetData(), new_len);
        slot.m_len = new_len;  // Update length (offset stays same)
        
        // If record got smaller, mark that there might be holes
        if (new_aligned_len < MAXALIGN(old_len)) {
            ph->m_has_hole = true;
        }
        
        rec.GetRecordId().sid = sid;
        return true;
    }
    
    // Case 2: Out-of-place update - need to find new space for larger record
    
    // Calculate space needed for new record (no slot overhead since reusing slot)
    FieldOffset space_needed = new_aligned_len;
    
    // Calculate current available contiguous space
    FieldOffset current_slot_space_end = PAGE_SIZE - sizeof(SlotData) * ph->m_nslots;
    FieldOffset available_space = current_slot_space_end - ph->m_fs_begin;
    
    // Try without compaction first
    if (available_space >= space_needed) {
        // Enough space - place record at end of used space
        FieldOffset new_offset = ph->m_fs_begin;
        
        // Copy new record data
        memcpy(m_pagebuf + new_offset, rec.GetData(), new_len);
        
        // Update slot to point to new location
        slot.m_off = new_offset;
        slot.m_len = new_len;
        
        // Update free space pointer
        ph->m_fs_begin += new_aligned_len;
        
        // Mark that old space is now a hole
        ph->m_has_hole = true;
        
        rec.GetRecordId().sid = sid;
        return true;
    }
    
    // Try with compaction
    if (ph->m_has_hole) {
        // Temporarily remove this record to see if compaction creates enough space
        FieldOffset old_offset = slot.m_off;
        slot.m_off = 0;  // Temporarily invalidate
        ph->m_cnt--;     // Temporarily decrease count
        
        CompactPage();
        
        // Recalculate available space after compaction
        current_slot_space_end = PAGE_SIZE - sizeof(SlotData) * ph->m_nslots;
        available_space = current_slot_space_end - ph->m_fs_begin;
        
        if (available_space >= space_needed) {
            // Success - place updated record
            FieldOffset new_offset = ph->m_fs_begin;
            
            // Copy new record data
            memcpy(m_pagebuf + new_offset, rec.GetData(), new_len);
            
            // Update slot with new data
            slot.m_off = new_offset;
            slot.m_len = new_len;
            
            // Update metadata
            ph->m_fs_begin += new_aligned_len;
            ph->m_cnt++;  // Restore count
            
            rec.GetRecordId().sid = sid;
            return true;
        }
        
        // Compaction didn't help - restore slot to invalid state and erase record
        // (we already decremented m_cnt above)
        slot.m_off = 0;
        slot.m_len = 0;
        
        // Clean up trailing invalid slots
        while (ph->m_nslots > 0 && !slot_array_end[-ph->m_nslots].IsValid()) {
            ph->m_nslots--;
        }
        
        // Reset page if now empty
        if (ph->m_cnt == 0) {
            ph->m_fs_begin = ph->m_ph_sz;
            ph->m_has_hole = false;
            ph->m_nslots = 0;
        }
        
        // Return true with INVALID_SID to indicate "would fit on empty page"
        rec.GetRecordId().sid = INVALID_SID;
        return true;
    }
    
    // No holes to compact - just erase the record and indicate failure
    slot.m_off = 0;
    slot.m_len = 0;
    ph->m_cnt--;
    
    // Clean up trailing invalid slots
    while (ph->m_nslots > 0 && !slot_array_end[-ph->m_nslots].IsValid()) {
        ph->m_nslots--;
    }
    
    // Reset page if now empty
    if (ph->m_cnt == 0) {
        ph->m_fs_begin = ph->m_ph_sz;
        ph->m_has_hole = false;
        ph->m_nslots = 0;
    }
    
    // Return true with INVALID_SID to indicate "would fit on empty page"
    rec.GetRecordId().sid = INVALID_SID;
    return true;
}

bool
VarlenDataPage::InsertRecordAt(SlotId sid, Record &rec) {
    if (sid < GetMinSlotId() || sid > GetMaxSlotId() + 1) {
        LOG(kError, "sid is out of range, got " SLOTID_FORMAT " but "
                    "expecting in [" SLOTID_FORMAT ", " SLOTID_FORMAT "]",
                    sid, GetMinSlotId(), GetMaxSlotId() + 1);
    }

    // No need to implement it at this point in Project heap file
    return false;
}

void
VarlenDataPage::RemoveSlot(SlotId sid) {
    CheckSID(sid);

    // No need to implement it at this point in Project heap file
}

void
VarlenDataPage::ShiftSlots(SlotId n, bool truncate) {
    // No need to implement it at this point in Project heap file
    // Hint: don't forget to update m_has_hole in the page header
    //
    // This is part of the bonus project for b-tree page rebalancing. No need
    // to implement this function if you do not want to implement b-tree page
    // rebalancing.
}

FieldOffset
VarlenDataPage::ComputeFreeSpace(FieldOffset usr_data_sz,
                                 SlotId num_recs,
                                 FieldOffset total_reclen) {
    // No need to implement it at this point in Project heap file
    return -1;
}

}   // namespace taco
