#include "catalog/CatCache.h"

#include "plan/TableInsert.h"
#include "execution/TableInsertState.h"
#include "index/Index.h"
#include "storage/Table.h"

namespace taco {

TableInsert::TableInsert(std::unique_ptr<PlanNode>&& child,
                         std::shared_ptr<const TableDesc> tabdesc)
: PlanNode(TAG(TableInsert), std::move(child))
, m_tabdesc(std::move(tabdesc))
{
    // Validate schema compatibility
    const Schema* child_schema = get_input_as<PlanNode>(0)->get_output_schema();
    const Schema* table_schema = m_tabdesc->GetSchema();
    
    if (!Schema::Compatible(child_schema, table_schema)) {
        LOG(kError, "Child schema is not compatible with table schema for insertion");
    }
}

std::unique_ptr<TableInsert>
TableInsert::Create(std::unique_ptr<PlanNode>&& child,
                    std::shared_ptr<const TableDesc> tabdesc) {
    return absl::WrapUnique(new TableInsert(std::move(child), tabdesc));
}

TableInsert::~TableInsert() {
    // Cleanup handled automatically
}

void
TableInsert::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
TableInsert::create_exec_state() const {
    // Create the table instance
    std::unique_ptr<Table> table = Table::Create(m_tabdesc);
    
    // Get all indexes for this table
    std::vector<std::unique_ptr<Index>> idxs;
    auto idx_list = g_catcache->GetIndexListForTable(m_tabdesc->GetTableEntry()->tabid());
    for (const auto& idx_desc : idx_list) {
        idxs.emplace_back(Index::Open(idx_desc));
    }
    
    // Create the child execution state
    std::unique_ptr<PlanExecState> child_state = 
        get_input_as<PlanNode>(0)->create_exec_state();
    
    return absl::WrapUnique(
        new TableInsertState(this, std::move(table), std::move(idxs), std::move(child_state)));
}

const Schema*
TableInsert::get_output_schema() const {
    // Return the action result schema (single INT8 column)
    return g_actsch;
}

}