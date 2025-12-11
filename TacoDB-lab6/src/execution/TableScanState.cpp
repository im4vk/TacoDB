#include "execution/TableScanState.h"

namespace taco
{

// temporarily disable -Wunused-function
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

    /*!
     * Encodes a record ID as a saved position in TableScanState.
     *
     * Feel free to devise your own encoding scheme. This function is only provided
     * as a hint of how to do so in Taco-DB.
     *
     * You might also want to decide how to denote the boundary cases (i.e., start
     * of scan and end of scan) in the saved positions. Hint: neither INVALID_PID
     * nor RESERVED_PID may appear in any valid record id.
     */
    static Datum
    RecordIdToTSSSavedPosition(RecordId recid)
    {
        // PageNumber and SlotId are both unsigned
        return Datum::From(
            (((uint64_t)recid.pid) << (sizeof(recid.sid) << 3)) |
            ((uint64_t)recid.sid));
    }

    static RecordId
    TSSSavedPositionToRecordId(DatumRef d)
    {
        uint64_t v = d.GetUInt64();
        return RecordId(
            (PageNumber)((v >> (sizeof(SlotId) << 3)) & (~(PageNumber)0)),
            (SlotId)(v & (~(SlotId)0)));
    }

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

    TableScanState::TableScanState(const TableScan *plan,
                                   std::unique_ptr<Table> table)
        : PlanExecState(TAG(TableScanState)), m_plan(plan), m_table(std::move(table)), m_at_end(false)
    {
        // Iterator will be initialized in init()
    }

    TableScanState::~TableScanState()
    {
        // Iterator's destructor will automatically call EndScan()
        // No need to manually call it here
    }

    void
    TableScanState::node_properties_to_string(std::string &buf, int indent) const
    {
        // For debugging purpose, you can implement it base on your need.
    }

    void
    TableScanState::init()
    {
        // Start scanning from the beginning
        m_iter = std::make_unique<Table::Iterator>(m_table->StartScan());
        m_current_record_data.clear();
        m_current_record.clear();
        m_at_end = false;
    }

    bool
    TableScanState::next_tuple()
    {
        ASSERT(m_iter != nullptr);

        // If we've already reached the end, don't call Next() again
        if (m_at_end)
        {
            return false;
        }

        // Move to the next record
        if (!m_iter->Next())
        {
            m_at_end = true;
            return false;
        }

        // Get the current record from the iterator
        const Record &record = m_iter->GetCurrentRecord();

        // Deserialize and cache the record to ensure memory safety
        const Schema *schema = m_plan->get_output_schema();
        m_current_record_data = schema->DissemblePayload(record.GetData());

        // Convert to NullableDatumRef
        m_current_record.clear();
        m_current_record.reserve(m_current_record_data.size());
        for (const Datum &datum : m_current_record_data)
        {
            m_current_record.emplace_back(datum);
        }

        (void)m_current_record;

        return true;
    }

    std::vector<NullableDatumRef>
    TableScanState::get_record()
    {
        // Return the cached record
        return m_current_record;
    }

    void
    TableScanState::close()
    {
        // End the scan and cleanup
        // The iterator's destructor will call EndScan() when reset
        m_iter.reset();
        m_current_record_data.clear();
        m_current_record.clear();
    }

    void
    TableScanState::rewind()
    {
        // Restart the scan from the beginning
        // Reset will call the iterator's destructor which calls EndScan()
        m_iter.reset();
        m_iter = std::make_unique<Table::Iterator>(m_table->StartScan());
        m_current_record_data.clear();
        m_current_record.clear();
        m_at_end = false;
    }

    Datum
    TableScanState::save_position() const
    {
        // Save the current position using the record ID
        if (m_iter && m_iter->IsAtValidRecord())
        {
            RecordId rid = m_iter->GetCurrentRecordId();
            return RecordIdToTSSSavedPosition(rid);
        }
        // Return null if not at a valid position
        return Datum::FromNull();
    }

    bool
    TableScanState::rewind(DatumRef saved_position)
    {
        // Handle null position (before first tuple) - just rewind to beginning
        if (saved_position.isnull())
        {
            rewind();
            return true;  // Rewinding to beginning is always valid
        }

        // Decode the saved position to a RecordId
        RecordId rid = TSSSavedPositionToRecordId(saved_position);

        // Start scanning from the saved position
        // Reset will call the iterator's destructor which calls EndScan()
        m_iter.reset();
        m_iter = std::make_unique<Table::Iterator>(m_table->StartScanFrom(rid));
        m_at_end = false;

        // After StartScanFrom(rid), the iterator is positioned BEFORE the record.
        // We need to call Next() to position AT the saved record and populate m_current_record.
        if (!m_iter->Next())
        {
            // Record not found - this shouldn't happen with a valid saved position
            m_current_record_data.clear();
            m_current_record.clear();
            return false;
        }

        // Populate m_current_record with the saved record
        const Record &record = m_iter->GetCurrentRecord();
        const Schema *schema = m_plan->get_output_schema();
        m_current_record_data = schema->DissemblePayload(record.GetData());

        m_current_record.clear();
        m_current_record.reserve(m_current_record_data.size());
        for (const Datum &datum : m_current_record_data)
        {
            m_current_record.emplace_back(datum);
        }

        return true;
    }

} // namespace taco
