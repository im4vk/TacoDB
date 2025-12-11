#include "plan/IndexScan.h"
#include "execution/IndexScanState.h"
#include "catalog/CatCache.h"

namespace taco {

IndexScan::IndexScan(std::shared_ptr<const IndexDesc> idxdesc,
                     const IndexKey* low, bool lower_isstrict,
                     const IndexKey* high, bool higher_isstrict)
: PlanNode(TAG(IndexScan))
, m_idxdesc(std::move(idxdesc))
, m_lower_isstrict(lower_isstrict)
, m_higher_isstrict(higher_isstrict)
{
    // Deep copy the index keys with proper memory management
    if (low || high) {
        const Schema* key_schema = m_idxdesc->GetKeySchema();
        size_t max_fields = key_schema->GetNumFields();
        
        // Reserve space for deep copied data to avoid reallocation
        m_key_data.reserve(max_fields * 2 + 1);
        
        if (low) {
            m_lower = IndexKey::Create(low->ToNullableDatumVector());
            // Deep copy any varlen data
            ((IndexKey*)m_lower.get())->DeepCopy(key_schema, m_key_data);
        }
        
        if (high) {
            m_upper = IndexKey::Create(high->ToNullableDatumVector());
            // Deep copy any varlen data
            ((IndexKey*)m_upper.get())->DeepCopy(key_schema, m_key_data);
        }
    }
}

std::unique_ptr<IndexScan>
IndexScan::Create(std::shared_ptr<const IndexDesc> idxdesc,
                  const IndexKey* low, bool lower_isstrict,
                  const IndexKey* high, bool higher_isstrict) {
    return absl::WrapUnique(
        new IndexScan(idxdesc, low, lower_isstrict, high, higher_isstrict));
}

IndexScan::~IndexScan() {
    // Unique pointers clean up automatically
}

void
IndexScan::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose
}

std::unique_ptr<PlanExecState>
IndexScan::create_exec_state() const {
    // Create the index instance
    std::unique_ptr<Index> idx = Index::Create(m_idxdesc);
    
    return std::unique_ptr<PlanExecState>(
        new IndexScanState(this, std::move(idx)));
}

const Schema*
IndexScan::get_output_schema() const {
    // Return the table schema (not just the index key schema)
    std::shared_ptr<const TableDesc> tabdesc = 
        g_catcache->FindTableDesc(m_idxdesc->GetIndexEntry()->idxtabid());
    return tabdesc->GetSchema();
}

};
