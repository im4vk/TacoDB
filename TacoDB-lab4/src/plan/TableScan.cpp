#include "plan/TableScan.h"
#include "execution/TableScanState.h"

#include <absl/strings/str_format.h>

namespace taco {

TableScan::TableScan(std::shared_ptr<const TableDesc> tabdesc)
: PlanNode(TAG(TableScan))
, m_tabdesc(std::move(tabdesc))
{
    // Store the table descriptor
}

std::unique_ptr<TableScan>
TableScan::Create(std::shared_ptr<const TableDesc> tabdesc) {
    ASSERT(tabdesc.get());
    return absl::WrapUnique(new TableScan(std::move(tabdesc)));
}

TableScan::~TableScan() {
    // Cleanup handled automatically
}

void
TableScan::node_properties_to_string(std::string &buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
TableScan::create_exec_state() const {
    // Open the table for scanning
    std::unique_ptr<Table> table = Table::Create(m_tabdesc);
    return absl::WrapUnique(new TableScanState(this, std::move(table)));
}

const Schema *
TableScan::get_output_schema() const {
    // Return the schema from the table descriptor
    return m_tabdesc->GetSchema();
}

}    // namespace taco
