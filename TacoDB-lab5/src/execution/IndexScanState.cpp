#include "execution/IndexScanState.h"
#include "storage/VarlenDataPage.h"
#include "storage/Table.h"
#include "catalog/CatCache.h"

namespace taco {

IndexScanState::IndexScanState(const IndexScan* plan,
                               std::unique_ptr<Index> idx)
: PlanExecState(TAG(IndexScan))
, m_plan(plan)
, m_idx(std::move(idx))
, m_iter(nullptr)
, m_table(nullptr)
, m_current_record_valid(false)
{
}

IndexScanState::~IndexScanState() {
    if (m_iter) {
        m_iter->EndScan();
    }
}

void
IndexScanState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging
}

void
IndexScanState::init() {
    // Get the table
    std::shared_ptr<const TableDesc> tabdesc = 
        g_catcache->FindTableDesc(m_plan->m_idxdesc->GetIndexEntry()->idxtabid());
    m_table = Table::Create(tabdesc);
    
    // Start the index scan
    const IndexKey* lower = m_plan->m_lower.get();
    const IndexKey* upper = m_plan->m_upper.get();
    
    m_iter = m_idx->StartScan(lower, m_plan->m_lower_isstrict,
                             upper, m_plan->m_higher_isstrict);
    
    m_current_record_valid = false;
}

bool
IndexScanState::next_tuple() {
    if (!m_iter) {
        return false;
    }
    
    // Advance the index iterator
    if (!m_iter->Next()) {
        m_current_record_valid = false;
        return false;
    }
    
    if (!m_iter->IsAtValidItem()) {
        m_current_record_valid = false;
        return false;
    }
    
    // Get the RecordId from the index
    RecordId recid = m_iter->GetCurrentRecordId();
    
    // Fetch the heap record from the table using StartScanFrom
    // NOTE: StartScanFrom creates an iterator positioned BEFORE the record
    // We must call Next() to advance to the actual record
    Table::Iterator table_iter = m_table->StartScanFrom(recid);
    
    // Advance to the record
    if (!table_iter.Next()) {
        m_current_record_valid = false;
        return false;
    }
    
    // Verify we're at the correct record
    if (!table_iter.IsAtValidRecord()) {
        m_current_record_valid = false;
        return false;
    }
    
    // Get the record
    const Record& heap_rec = table_iter.GetCurrentRecord();
    
    // Deserialize the record into Datum vector
    const Schema* schema = m_plan->get_output_schema();
    m_current_data = schema->DissemblePayload(heap_rec.GetData());
    m_current_record_valid = true;
    
    return true;
}

std::vector<NullableDatumRef>
IndexScanState::get_record() {
    if (!m_current_record_valid) {
        return {};
    }
    
    // Convert Datum vector to NullableDatumRef vector
    std::vector<NullableDatumRef> result;
    result.reserve(m_current_data.size());
    for (const auto& d : m_current_data) {
        result.emplace_back(d);
    }
    return result;
}

void
IndexScanState::close() {
    if (m_iter) {
        m_iter->EndScan();
        m_iter.reset();
    }
    m_current_record_valid = false;
}

void
IndexScanState::rewind() {
    // Re-initialize the scan
    close();
    init();
}

Datum
IndexScanState::save_position() const {
    // Save the current RecordId from the index iterator
    if (m_iter && m_iter->IsAtValidItem()) {
        RecordId rid = m_iter->GetCurrentRecordId();
        // Encode RecordId as uint64: (pid << 32) | sid
        uint64_t encoded = (((uint64_t)rid.pid) << 32) | ((uint64_t)rid.sid);
        return Datum::From(encoded);
    }
    // Return null if not at a valid position
    return Datum::FromNull();
}

bool
IndexScanState::rewind(DatumRef saved_position) {
    // Check for null (invalid position)
    if (saved_position.isnull()) {
        return false;
    }
    
    // Decode the RecordId
    uint64_t encoded = saved_position.GetUInt64();
    RecordId target_rid;
    target_rid.pid = (PageNumber)(encoded >> 32);
    target_rid.sid = (SlotId)(encoded & 0xFFFFFFFF);
    
    // Restart the index scan from the beginning
    close();
    init();
    
    // Iterate until we find the target RecordId
    while (m_iter->Next()) {
        if (!m_iter->IsAtValidItem()) {
            return false;
        }
        
        RecordId current_rid = m_iter->GetCurrentRecordId();
        if (current_rid.pid == target_rid.pid && current_rid.sid == target_rid.sid) {
            // Found it! Fetch the heap record
            Table::Iterator table_iter = m_table->StartScanFrom(current_rid);
            if (!table_iter.Next() || !table_iter.IsAtValidRecord()) {
                return false;
            }
            
            // Deserialize the record
            const Record& heap_rec = table_iter.GetCurrentRecord();
            const Schema* schema = m_plan->get_output_schema();
            m_current_data = schema->DissemblePayload(heap_rec.GetData());
            m_current_record_valid = true;
            
            return true;
        }
    }
    
    // RecordId not found
    return false;
}


}
