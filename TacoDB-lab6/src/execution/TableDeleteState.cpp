#include "execution/TableDeleteState.h"
#include "storage/Table.h"
#include "storage/VarlenDataPage.h"

namespace taco {

TableDeleteState::TableDeleteState(const TableDelete* plan,
                                   std::unique_ptr<Table>&& table,
                                   std::vector<std::unique_ptr<Index>>&& idxs)
: PlanExecState(TAG(TableDeleteState))
, m_plan(plan)
, m_table(std::move(table))
, m_idxs(std::move(idxs))
, m_result_returned(false)
{
    // Initialize result count
    m_result_count = Datum::From((uint64_t)0);
}

TableDeleteState::~TableDeleteState() {
    // Cleanup handled automatically
}

void
TableDeleteState::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

void
TableDeleteState::init() {
    // Reset state
    m_result_returned = false;
    m_result_count = Datum::From((uint64_t)0);
    m_result_ref.clear();
}

bool
TableDeleteState::next_tuple() {
    // Table delete returns exactly one record (the count)
    if (m_result_returned) {
        return false;
    }
    
    // Scan the table and delete matching records
    uint64_t count = 0;
    const Schema* schema = m_table->GetTableDesc()->GetSchema();
    
    // Collect record IDs to delete (can't delete while iterating)
    std::vector<RecordId> to_delete;
    
    Table::Iterator iter = m_table->StartScan();
    while (iter.Next()) {
        const Record& record = iter.GetCurrentRecord();
        
        // Deserialize the record
        std::vector<NullableDatumRef> record_refs = schema->DissemblePayload(record.GetData());
        
        // Evaluate the condition
        Datum cond_result = m_plan->m_cond->Eval(record_refs);
        
        // If condition is true, mark for deletion
        if (!cond_result.isnull() && cond_result.GetBool()) {
            to_delete.push_back(iter.GetCurrentRecordId());
        }
    }
    iter.EndScan();
    
    // Delete all marked records
    for (const RecordId& rid : to_delete) {
        // Get the record before deleting (for index updates)
        const Record* rec = m_table->GetRecord(rid);
        if (rec) {
            std::vector<NullableDatumRef> record_refs = schema->DissemblePayload(rec->GetData());
            
            // Delete from indexes first
            for (auto& idx : m_idxs) {
                idx->DeleteEntry(record_refs, rid);
            }
        }
        
        // Delete from table
        m_table->EraseRecord(rid);
        count++;
    }
    
    // Store the result
    m_result_count = Datum::From(count);
    m_result_ref.clear();
    m_result_ref.emplace_back(m_result_count);
    
    m_result_returned = true;
    return true;
}

std::vector<NullableDatumRef>
TableDeleteState::get_record() {
    // Return the deletion count
    return m_result_ref;
}

void
TableDeleteState::close() {
    // Reset state
    m_result_returned = false;
    m_result_ref.clear();
}

void
TableDeleteState::rewind() {
    // Table delete cannot be rewound
    LOG(kError, "TableDelete operation cannot be rewound");
}

}