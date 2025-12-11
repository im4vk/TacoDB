#include "execution/TableInsertState.h"
#include "storage/Table.h"

namespace taco {

TableInsertState::TableInsertState(const TableInsert* plan,
                                   std::unique_ptr<Table>&& table,
                                   std::vector<std::unique_ptr<Index>>&& idxs,
                                   std::unique_ptr<PlanExecState>&& child)
: PlanExecState(TAG(TableInsertState), std::move(child))
, m_plan(plan)
, m_table(std::move(table))
, m_idxs(std::move(idxs))
, m_result_returned(false)
{
    // Initialize result count
    m_result_count = Datum::From((uint64_t)0);
}

TableInsertState::~TableInsertState() {
    // Cleanup handled automatically
}

void
TableInsertState::node_properties_to_string(std::string &buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

void
TableInsertState::init() {
    // Initialize the child
    get_input_as<PlanExecState>(0)->init();
    m_result_returned = false;
    m_result_count = Datum::From((uint64_t)0);
    m_result_ref.clear();
}

bool
TableInsertState::next_tuple() {
    // Table insert returns exactly one record (the count)
    if (m_result_returned) {
        return false;
    }
    
    // Insert all records from the child
    uint64_t count = 0;
    PlanExecState* child = get_input_as<PlanExecState>(0);
    const Schema* schema = m_table->GetTableDesc()->GetSchema();
    
    while (child->next_tuple()) {
        std::vector<NullableDatumRef> child_record = child->get_record();
        
        // Serialize the record
        std::vector<Datum> record_data = schema->AssemblePayload(child_record);
        
        // Insert the record into the table
        RecordId rid = m_table->InsertRecord(record_data);
        
        // Update all indexes
        for (auto& idx : m_idxs) {
            idx->InsertEntry(child_record, rid);
        }
        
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
TableInsertState::get_record() {
    // Return the insertion count
    return m_result_ref;
}

void
TableInsertState::close() {
    // Close the child execution state
    get_input_as<PlanExecState>(0)->close();
    m_result_returned = false;
    m_result_ref.clear();
}

void
TableInsertState::rewind() {
    // Table insert cannot be rewound
    LOG(kError, "TableInsert operation cannot be rewound");
}

}