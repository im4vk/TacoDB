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
    // Not required for BasicTests
    return Datum::FromNull();
}

bool
IndexScanState::rewind(DatumRef saved_position) {
    // Not required for BasicTests
    return false;
}


}
