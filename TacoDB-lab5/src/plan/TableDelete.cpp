#include "catalog/CatCache.h"

#include "plan/TableDelete.h"
#include "execution/TableDeleteState.h"
#include "storage/Table.h"
#include "index/Index.h"

namespace taco {

TableDelete::TableDelete(std::shared_ptr<const TableDesc> tabdesc,
                         std::unique_ptr<ExprNode>&& cond)
: PlanNode(TAG(TableDelete))
, m_tabdesc(std::move(tabdesc))
, m_cond(std::move(cond))
{
    // TableDelete has no child plan
}

std::unique_ptr<TableDelete>
TableDelete::Create(std::shared_ptr<const TableDesc> tabdesc,
                    std::unique_ptr<ExprNode>&& cond) {
    return absl::WrapUnique(new TableDelete(tabdesc, std::move(cond)));
}

TableDelete::~TableDelete() {
    // Cleanup handled automatically
}

void
TableDelete::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
TableDelete::create_exec_state() const {
    // Create the table instance
    std::unique_ptr<Table> table = Table::Create(m_tabdesc);
    
    // Get all indexes for this table
    std::vector<std::unique_ptr<Index>> idxs;
    auto idx_list = g_catcache->GetIndexListForTable(m_tabdesc->GetTableEntry()->tabid());
    for (const auto& idx_desc : idx_list) {
        idxs.emplace_back(Index::Open(idx_desc));
    }
    
    return absl::WrapUnique(
        new TableDeleteState(this, std::move(table), std::move(idxs)));
}

const Schema*
TableDelete::get_output_schema() const {
    // Return the action result schema (single INT8 column)
    return g_actsch;
}

}