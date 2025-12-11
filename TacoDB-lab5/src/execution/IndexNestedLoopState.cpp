#include "execution/IndexNestedLoopState.h"
#include "plan/IndexNestedLoop.h"
#include "catalog/CatCache.h"
#include "storage/Table.h"
#include "index/IndexKey.h"
#include "index/tuple_compare.h"

namespace taco {

IndexNestedLoopState::IndexNestedLoopState(const IndexNestedLoop* plan,
                                           std::unique_ptr<PlanExecState>&& outer_state)
: PlanExecState(TAG(IndexNestedLoopState), std::move(outer_state))
, m_plan(plan)
, m_inner_idx(nullptr)
, m_inner_iter(nullptr)
, m_inner_table(nullptr)
, m_initialized(false)
, m_at_end(false)
, m_has_current_tuple(false)
, m_outer_has_tuple(false)
{
}

IndexNestedLoopState::~IndexNestedLoopState() {
    if (m_inner_iter) {
        m_inner_iter->EndScan();
    }
}

void
IndexNestedLoopState::node_properties_to_string(std::string &buf,
                                                int indent) const {
}

void
IndexNestedLoopState::init() {
    // Initialize outer child
    get_child(0)->init();
    
    // Create index for inner relation
    m_inner_idx = Index::Create(m_plan->m_inner_idxdesc);
    
    // Get inner table
    Oid inner_tabid = m_plan->m_inner_idxdesc->GetIndexEntry()->idxtabid();
    std::shared_ptr<const TableDesc> inner_tabdesc = g_catcache->FindTableDesc(inner_tabid);
    m_inner_table = Table::Create(inner_tabdesc);
    
    m_initialized = true;
    m_at_end = false;
    m_has_current_tuple = false;
    m_outer_has_tuple = false;
    m_inner_iter = nullptr;
}

bool
IndexNestedLoopState::next_tuple() {
    std::cout << "[DEBUG] next_tuple: m_initialized=" << m_initialized 
              << " m_at_end=" << m_at_end << std::endl;
    if (!m_initialized || m_at_end) {
        std::cout << "[DEBUG] next_tuple: returning false (not init or at end)" << std::endl;
        m_has_current_tuple = false;
        return false;
    }
    
    while (true) {
        // Try to get next inner tuple for current outer tuple
        if (m_inner_iter) {
            if (m_inner_iter->Next() && m_inner_iter->IsAtValidItem()) {
                // Fetch heap record
                RecordId inner_recid = m_inner_iter->GetCurrentRecordId();
                Table::Iterator table_iter = m_inner_table->StartScanFrom(inner_recid);
                
                if (table_iter.Next() && table_iter.IsAtValidRecord()) {
                    const Record& inner_rec = table_iter.GetCurrentRecord();
                    
                    // Deserialize inner record
                    Oid inner_tabid = m_plan->m_inner_idxdesc->GetIndexEntry()->idxtabid();
                    std::shared_ptr<const TableDesc> inner_tabdesc = g_catcache->FindTableDesc(inner_tabid);
                    const Schema* inner_schema = inner_tabdesc->GetSchema();
                    m_current_inner_data = inner_schema->DissemblePayload(inner_rec.GetData());
                    
                    // Concatenate outer and inner records
                    m_current_record.clear();
                    m_current_record.reserve(m_current_outer_record.size() + m_current_inner_data.size());
                    for (const auto& d : m_current_outer_record) {
                        m_current_record.emplace_back(d);
                    }
                    for (const auto& d : m_current_inner_data) {
                        m_current_record.emplace_back(d);
                    }
                    
                    m_has_current_tuple = true;
                    return true;
                }
            }
            
            // Inner iterator exhausted for this outer tuple
            m_inner_iter->EndScan();
            m_inner_iter = nullptr;
        }
        
        // Advance outer
        m_outer_has_tuple = get_child(0)->next_tuple();
        std::cout << "[DEBUG] next_tuple: outer next_tuple returned " << m_outer_has_tuple << std::endl;
        if (!m_outer_has_tuple) {
            m_at_end = true;
            m_has_current_tuple = false;
            return false;
        }
        
        // Get current outer record
        m_current_outer_record = get_child(0)->get_record();
        
        // Evaluate join expressions on outer record to build search keys
        std::vector<Datum> key_values;
        size_t num_exprs = m_plan->m_joinexprs_outer.size();
        
        // Build key values from join expressions
        for (size_t i = 0; i < num_exprs; ++i) {
            if (m_plan->m_joinexprs_outer[i]) {
                Datum val = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                key_values.push_back(std::move(val));
            } else {
                // Null expression means no lower bound for this key
                break;
            }
        }
        
        // Build lower and upper keys for index scan
        bool lower_isstrict = m_plan->m_lower_isstrict;
        bool upper_isstrict = m_plan->m_upper_isstrict;
        
        // Determine if we have a lower bound
        bool has_lower = !key_values.empty() && m_plan->m_joinexprs_outer.back() != nullptr;
        
        // Build keys - evaluate upper expression first if it exists
        if (m_plan->m_upper_expr) {
            // Evaluate upper expression
            Datum upper_val = m_plan->m_upper_expr->Eval(m_current_outer_record);
            
            // Build lower and upper key values
            std::vector<Datum> lower_key_values;
            std::vector<Datum> upper_key_values;
            
            // Move all but last element to both vectors
            for (size_t i = 0; i + 1 < key_values.size(); ++i) {
                // Re-evaluate expression for each key
                Datum val1 = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                Datum val2 = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                lower_key_values.push_back(std::move(val1));
                upper_key_values.push_back(std::move(val2));
            }
            
            // Add lower and upper bound for last key
            lower_key_values.push_back(std::move(key_values.back()));
            upper_key_values.push_back(std::move(upper_val));
            
            auto lower_key = IndexKey::Create(lower_key_values);
            auto upper_key = IndexKey::Create(upper_key_values);
            
            m_inner_iter = m_inner_idx->StartScan(
                lower_key.get(), lower_isstrict,
                upper_key.get(), upper_isstrict);
        } else if (has_lower) {
            // No upper expression, use same key for lower and upper (equality)
            auto lower_key = IndexKey::Create(key_values);
            
            // Re-evaluate all expressions for upper key
            std::vector<Datum> upper_key_values;
            for (size_t i = 0; i < key_values.size(); ++i) {
                if (m_plan->m_joinexprs_outer[i]) {
                    upper_key_values.push_back(m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record));
                }
            }
            auto upper_key = IndexKey::Create(upper_key_values);
            
            m_inner_iter = m_inner_idx->StartScan(
                lower_key.get(), lower_isstrict,
                upper_key.get(), upper_isstrict);
        } else {
            // No bounds, scan all
            m_inner_iter = m_inner_idx->StartScan(nullptr, false, nullptr, false);
        }
    }
}

std::vector<NullableDatumRef>
IndexNestedLoopState::get_record() {
    return m_current_record;
}

void
IndexNestedLoopState::close() {
    if (m_inner_iter) {
        m_inner_iter->EndScan();
        m_inner_iter = nullptr;
    }
    
    get_child(0)->close();
    
    m_current_outer_record.clear();
    m_current_inner_data.clear();
    m_current_record.clear();
}

void
IndexNestedLoopState::rewind() {
    if (m_inner_iter) {
        m_inner_iter->EndScan();
        m_inner_iter = nullptr;
    }
    
    get_child(0)->rewind();
    
    m_at_end = false;
    m_has_current_tuple = false;
    m_outer_has_tuple = false;
    m_current_outer_record.clear();
    m_current_inner_data.clear();
    m_current_record.clear();
}

Datum
IndexNestedLoopState::save_position() const {
    // Save outer position and current inner position (if any)
    Datum outer_pos = get_child(0)->save_position();
    
    std::cout << "[DEBUG] save_position: m_has_current_tuple=" << m_has_current_tuple 
              << " m_inner_iter=" << (m_inner_iter ? "valid" : "null") << std::endl;
    
    if (!m_has_current_tuple || !m_inner_iter || !m_inner_iter->IsAtValidItem()) {
        // No current inner tuple, just save outer position
        std::cout << "[DEBUG] save_position: saving with null inner marker" << std::endl;
        Datum d[2] = {
            std::move(outer_pos),
            Datum::FromNull()
        };
        return DataArray::From(d, 2);
    }
    std::cout << "[DEBUG] save_position: saving with valid inner marker" << std::endl;
    
    // Save current inner key and recid
    const Record& inner_key_rec = m_inner_iter->GetCurrentItem();
    RecordId inner_recid = m_inner_iter->GetCurrentRecordId();
    
    // Serialize inner key
    const Schema* key_schema = m_plan->m_inner_idxdesc->GetKeySchema();
    std::vector<Datum> key_values = key_schema->DissemblePayload(inner_key_rec.GetData());
    
    // Create DataArray with: outer_pos, num_key_fields, key_fields..., recid
    std::vector<Datum> data_vec;
    data_vec.push_back(std::move(outer_pos));
    data_vec.push_back(Datum::From((uint64_t)key_values.size()));
    for (auto& kv : key_values) {
        data_vec.push_back(std::move(kv));
    }
    data_vec.push_back(Datum::From(inner_recid.pid));
    data_vec.push_back(Datum::From((uint64_t)inner_recid.sid));
    
    return DataArray::From(data_vec.data(), data_vec.size());
}

bool
IndexNestedLoopState::rewind(DatumRef saved_position) {
    if (saved_position.isnull()) {
        std::cout << "[DEBUG] rewind: saved_position is null" << std::endl;
        return false;
    }
    
    // Extract outer position
    DatumRef outer_pos = DataArray::GetDatum(saved_position, 0);
    size_t array_len = DataArray::GetArrayLength(saved_position);
    
    // Check if we had an inner position:
    // - If array_len == 2, we have outer_pos + null marker (no inner)
    // - If array_len > 2, we have outer_pos + num_key_fields + keys + recid
    if (array_len <= 2) {
        std::cout << "[DEBUG] rewind: array_len=" << array_len << " (before first)" << std::endl;
        std::cout << "[DEBUG] rewind: outer_pos.isnull()=" << outer_pos.isnull() << std::endl;
        
        // No inner position saved - this is "before first tuple"
        // Reset to beginning and return false (not a valid tuple position)
        if (m_inner_iter) {
            m_inner_iter->EndScan();
            m_inner_iter = nullptr;
        }
        
        // Reset outer to beginning - use no-arg rewind() since outer_pos might be null/invalid
        get_child(0)->rewind();
        
        m_has_current_tuple = false;
        m_outer_has_tuple = false;
        m_at_end = false;
        m_current_outer_record.clear();
        m_current_record.clear();
        m_current_inner_data.clear();
        
        // Return false to indicate "not at a valid tuple"
        return false;
    }
    
    // We have an inner position - need to restore full state
    std::cout << "[DEBUG] rewind: have inner position" << std::endl;
    
    // Rewind outer first
    bool outer_rewind_success = get_child(0)->rewind(outer_pos);
    std::cout << "[DEBUG] rewind: outer_rewind_success=" << outer_rewind_success << std::endl;
    
    if (!outer_rewind_success) {
        std::cout << "[DEBUG] rewind: outer rewind failed" << std::endl;
        return false;
    }
    
    // After successful rewind, the outer child should be positioned at the saved tuple.
    // Do NOT call next_tuple() here - it would advance past the saved position!
    m_current_outer_record = get_child(0)->get_record();
    m_outer_has_tuple = !m_current_outer_record.empty();
    std::cout << "[DEBUG] rewind: outer record size=" << m_current_outer_record.size() << std::endl;
    
    if (m_current_outer_record.empty()) {
        std::cout << "[DEBUG] rewind: outer record is empty" << std::endl;
        return false;
    }
    
    // Extract inner key and recid (index 1 is num_key_fields)
    uint64_t num_key_fields = DataArray::GetDatum(saved_position, 1).GetUInt64();
    
    // Build vector of Datum for creating the IndexKey (use Datum not DatumRef for owned copies)
    std::vector<Datum> key_values;
    key_values.reserve(num_key_fields);
    for (uint64_t i = 0; i < num_key_fields; ++i) {
        key_values.emplace_back(DataArray::GetDatum(saved_position, 2 + i));
    }
    
    PageNumber saved_pageid = DataArray::GetDatum(saved_position, 2 + num_key_fields).GetUInt32();
    SlotId saved_slotid = DataArray::GetDatum(saved_position, 3 + num_key_fields).GetUInt64();
    RecordId saved_recid{saved_pageid, saved_slotid};
    
    // End any existing scan first
    if (m_inner_iter) {
        m_inner_iter->EndScan();
        m_inner_iter = nullptr;
    }
    
    // Start index scan from saved key
    // Use the same key as upper bound to constrain the scan
    auto lower_key = IndexKey::Create(key_values);
    auto upper_key = IndexKey::Create(key_values);
    
    // Start scan from the saved key (non-strict bounds for equality)
    m_inner_iter = m_inner_idx->StartScan(lower_key.get(), false, upper_key.get(), false);
    
    std::cout << "[DEBUG] rewind: looking for saved_recid=(" << saved_recid.pid << ", " << saved_recid.sid << ")" << std::endl;
    
    // Scan linearly to find the saved recid
    int scan_count = 0;
    while (m_inner_iter->Next() && m_inner_iter->IsAtValidItem()) {
        RecordId current_recid = m_inner_iter->GetCurrentRecordId();
        scan_count++;
        std::cout << "[DEBUG] rewind: scan " << scan_count << ": (" << current_recid.pid << ", " << current_recid.sid << ")" << std::endl;
        
        if (current_recid == saved_recid) {
            std::cout << "[DEBUG] rewind: found matching recid!" << std::endl;
            // Found the saved position, fetch heap record
            Table::Iterator table_iter = m_inner_table->StartScanFrom(current_recid);
            
            if (table_iter.Next() && table_iter.IsAtValidRecord()) {
                const Record& inner_rec = table_iter.GetCurrentRecord();
                
                // Deserialize inner record
                Oid inner_tabid = m_plan->m_inner_idxdesc->GetIndexEntry()->idxtabid();
                std::shared_ptr<const TableDesc> inner_tabdesc = g_catcache->FindTableDesc(inner_tabid);
                const Schema* inner_schema = inner_tabdesc->GetSchema();
                m_current_inner_data = inner_schema->DissemblePayload(inner_rec.GetData());
                
                // Concatenate outer and inner records
                m_current_record.clear();
                m_current_record.reserve(m_current_outer_record.size() + m_current_inner_data.size());
                for (const auto& d : m_current_outer_record) {
                    m_current_record.emplace_back(d);
                }
                for (const auto& d : m_current_inner_data) {
                    m_current_record.emplace_back(d);
                }
                
                m_has_current_tuple = true;
                m_at_end = false;
                return true;
            }
        }
        
        if (scan_count > 100) {
            std::cout << "[DEBUG] rewind: exceeded 100 scans" << std::endl;
            break;
        }
    }
    
    // Couldn't find the saved recid
    std::cout << "[DEBUG] rewind: couldn't find saved recid after " << scan_count << " scans" << std::endl;
    return false;
}


}   // namespace taco

