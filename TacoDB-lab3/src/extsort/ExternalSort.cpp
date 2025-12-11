#include "extsort/ExternalSort.h"
#include <queue>
#include <algorithm>

namespace taco {

ExternalSort::ExternalSort(const SortCompareFunction& comp, size_t merge_ways)
: m_current_pass(0)
, m_merge_ways(merge_ways)
, m_cmp(comp)
{
    // Create two temporary files for the merge process
    m_file[0] = g_fileman->Open(TMP_FILEID_MASK | INVALID_FID);
    m_file[1] = g_fileman->Open(TMP_FILEID_MASK | INVALID_FID);
    m_start_page[0] = INVALID_PID;
    m_start_page[1] = INVALID_PID;
}

ExternalSort::~ExternalSort() {
    // Close temporary files (they are auto-deleted since they're temporary)
    if (m_file[0]) {
        m_file[0]->Close();
        m_file[0].reset();
    }
    if (m_file[1]) {
        m_file[1]->Close();
        m_file[1].reset();
    }
}

std::unique_ptr<ExternalSort>
ExternalSort::Create(const SortCompareFunction& comp, size_t merge_ways) {
    return absl::WrapUnique(new ExternalSort(comp, merge_ways));
}

void
ExternalSort::SortInitialRuns(ItemIterator* input_iter) {
    // Clear any previous run boundaries
    m_run_boundaries.clear();
    
    // Allocate memory for buffering items: m_merge_ways pages
    size_t buffer_size = m_merge_ways * PAGE_SIZE;
    std::unique_ptr<char[]> buffer(new char[buffer_size]);
    
    // Vector to track records (offset and length) in the buffer
    std::vector<std::pair<size_t, FieldOffset>> records;
    
    PageNumber current_page_boundary = 0;
    
    
    
    // Variables to handle overflow item (item that didn't fit in previous buffer)
    std::unique_ptr<char[]> overflow_item;
    FieldOffset overflow_len = 0;
    bool has_overflow = false;
    
    bool has_more_items = true;
    size_t buffer_offset = 0;
    int run_number = 0;
    
    while (has_more_items) {
        // Fill the buffer with items from the input iterator
        buffer_offset = 0;
        records.clear();
        
        // First, handle any overflow item from the previous run
        if (has_overflow) {
            size_t aligned_len = MAXALIGN(overflow_len);
            memcpy(buffer.get() + buffer_offset, overflow_item.get(), overflow_len);
            records.emplace_back(buffer_offset, overflow_len);
            buffer_offset += aligned_len;
            has_overflow = false;
        }
        
        // Now fill the rest of the buffer
        while (input_iter->Next()) {
            FieldOffset item_len;
            const char* item = input_iter->GetCurrentItem(item_len);
            size_t aligned_len = MAXALIGN(item_len);
            
            // Check if this item fits in the remaining buffer
            if (buffer_offset + aligned_len > buffer_size) {
                // Buffer is full, save this item for the next run
                overflow_item.reset(new char[item_len]);
                memcpy(overflow_item.get(), item, item_len);
                overflow_len = item_len;
                has_overflow = true;
                break;
            }
            
            // Copy the item into the buffer
            memcpy(buffer.get() + buffer_offset, item, item_len);
            records.emplace_back(buffer_offset, item_len);
            buffer_offset += aligned_len;
        }
        
        // If we didn't break due to overflow and the iterator has no more items
        if (!has_overflow) {
            has_more_items = false;
        }
        
        // If no records were read, we're done
        if (records.empty()) {
            break;
        }
        
        
        // Sort the records in memory using the comparison function
        std::sort(records.begin(), records.end(),
            [this, &buffer](const std::pair<size_t, FieldOffset>& a,
                           const std::pair<size_t, FieldOffset>& b) {
                return m_cmp(buffer.get() + a.first, buffer.get() + b.first) < 0;
            });
        
        
        // Write the sorted run to m_file[0]
        // Allocate pages and insert records using VarlenDataPage
        char* page_buf = new char[PAGE_SIZE];
        VarlenDataPage::InitializePage(page_buf);
        VarlenDataPage page(page_buf);
        // Allocate a page in the temp file (extends the file)
        PageNumber current_pid = m_file[0]->AllocatePage();
        PageNumber run_start_pid = current_pid;
        // Track the first page if this is the first run
        if (m_start_page[0] == INVALID_PID) {
            m_start_page[0] = current_pid;
        }
        
        
        int records_written = 0;
        
        for (const auto& rec_info : records) {
            const char* rec_data = buffer.get() + rec_info.first;
            FieldOffset rec_len = rec_info.second;
            
            // Try to insert the record into the current page
            Record rec(rec_data, rec_len);
            if (!page.InsertRecord(rec)) {
                // Page is full, write it out and allocate a new page
                m_file[0]->WritePage(current_pid, page_buf);
                current_page_boundary++;
                
                current_pid = m_file[0]->AllocatePage();
                VarlenDataPage::InitializePage(page_buf);
                page = VarlenDataPage(page_buf);
                
                // Insert the record into the new page
                bool inserted = page.InsertRecord(rec);
                ASSERT(inserted); // Should always succeed on an empty page
            }
            records_written++;
        }
        
        // Write the last page of this run
        m_file[0]->WritePage(current_pid, page_buf);
        current_page_boundary++;
        delete[] page_buf;
        
        // Save the boundary for this run
        m_run_boundaries.push_back(current_page_boundary);
        
        run_number++;
    }
    
    // Flush the file to ensure all data is written
    m_file[0]->Flush();
    
    for (size_t i = 0; i < m_run_boundaries.size(); ++i) {
    }
}

PageNumber
ExternalSort::MergeInternalRuns(size_t low_run, size_t high_run, PageNumber output_start_page) {
    // Input file is m_file[1 - m_current_pass], output is m_file[m_current_pass]
    File* input_file = m_file[1 - m_current_pass].get();
    File* output_file = m_file[m_current_pass].get();
    PageNumber input_start_page = m_start_page[1 - m_current_pass];
    
    
    // Structure to represent an item in the merge process
    // Use pointers instead of copying data - buffers are kept alive in input_buffers
    struct MergeItem {
        const char* data;  // Pointer to data in page buffer
        FieldOffset len;
        size_t run_idx;
        
        MergeItem(const char* d, FieldOffset l, size_t r)
        : data(d), len(l), run_idx(r) {}
    };
    
    // Custom comparator for the priority queue (min-heap)
    auto cmp_wrapper = [this](const MergeItem& a, const MergeItem& b) {
        // Return true if a > b (for min-heap)
        return m_cmp(a.data, b.data) > 0;
    };
    
    std::priority_queue<MergeItem, std::vector<MergeItem>, decltype(cmp_wrapper)> min_heap(cmp_wrapper);
    
    // Allocate buffers for each run + 1 output buffer
    size_t num_runs = high_run - low_run + 1;
    std::vector<std::unique_ptr<char[]>> input_buffers(num_runs);
    std::vector<VarlenDataPage> input_pages;
    std::vector<SlotId> current_slots(num_runs);
    std::vector<PageNumber> current_page_nums(num_runs);
    std::vector<PageNumber> run_end_pages(num_runs);
    
    // Initialize input buffers and load first pages
    for (size_t i = 0; i < num_runs; ++i) {
        input_buffers[i].reset(new char[PAGE_SIZE]);
        
        // Determine the start and end pages for this run
        PageNumber start_page = (low_run + i == 0) ? 0 : m_run_boundaries[low_run + i - 1];
        PageNumber end_page = m_run_boundaries[low_run + i];
        
        current_page_nums[i] = start_page;
        run_end_pages[i] = end_page;
        
        
        if (start_page < end_page) {
            // Read the first page of this run (offset by input file's start page)
            PageNumber physical_page = input_start_page + start_page;
            input_file->ReadPage(physical_page, input_buffers[i].get());
            input_pages.emplace_back(input_buffers[i].get());
            current_slots[i] = input_pages[i].GetMinSlotId();
            
            
            // Add the first item from this run to the heap
            if (current_slots[i] <= input_pages[i].GetMaxSlotId() &&
                input_pages[i].IsOccupied(current_slots[i])) {
                FieldOffset len;
                const char* data = input_pages[i].GetRecordBuffer(current_slots[i], &len);
                min_heap.emplace(data, len, i);
            }
        } else {
            // Empty run
            input_pages.emplace_back(nullptr);
            current_slots[i] = INVALID_SID;
        }
    }
    
    // Allocate output buffer
    std::unique_ptr<char[]> output_buffer(new char[PAGE_SIZE]);
    VarlenDataPage::InitializePage(output_buffer.get());
    VarlenDataPage output_page(output_buffer.get());
    PageNumber output_page_num = output_file->AllocatePage();
    
    // Track the first page for this pass (only set it once per pass)
    if (output_start_page == 0) {
        // This is the first merge group in this pass
        m_start_page[m_current_pass] = output_page_num;
    }
    
    PageNumber output_start_page_actual = output_page_num;
    
    int total_records_merged = 0;
    
    // Merge process
    while (!min_heap.empty()) {
        // Get the smallest item
        MergeItem min_item = min_heap.top();
        min_heap.pop();
        
        // Insert it into the output page
        Record rec(min_item.data, min_item.len);
        if (!output_page.InsertRecord(rec)) {
            // Output page is full, write it and allocate a new one
            output_file->WritePage(output_page_num, output_buffer.get());
            output_page_num = output_file->AllocatePage();
            
            VarlenDataPage::InitializePage(output_buffer.get());
            output_page = VarlenDataPage(output_buffer.get());
            
            // Insert into the new page
            bool inserted = output_page.InsertRecord(rec);
            ASSERT(inserted); // Should succeed on empty page
        }
        total_records_merged++;
        
        // Advance the iterator for the run that provided this item
        size_t run_idx = min_item.run_idx;
        current_slots[run_idx]++;
        
        // Check if we need to load the next page from this run
        bool found_next = false;
        while (current_page_nums[run_idx] < run_end_pages[run_idx]) {
            if (current_slots[run_idx] <= input_pages[run_idx].GetMaxSlotId() &&
                input_pages[run_idx].IsOccupied(current_slots[run_idx])) {
                // Found next item in current page
                FieldOffset len;
                const char* data = input_pages[run_idx].GetRecordBuffer(current_slots[run_idx], &len);
                min_heap.emplace(data, len, run_idx);
                found_next = true;
                break;
            } else {
                // Move to next page in this run
                current_page_nums[run_idx]++;
                if (current_page_nums[run_idx] < run_end_pages[run_idx]) {
                    // Offset by input file's start page
                    input_file->ReadPage(input_start_page + current_page_nums[run_idx], 
                                        input_buffers[run_idx].get());
                    input_pages[run_idx] = VarlenDataPage(input_buffers[run_idx].get());
                    current_slots[run_idx] = input_pages[run_idx].GetMinSlotId();
                } else {
                    break;
                }
            }
        }
    }
    
    // Write the last output page
    output_file->WritePage(output_page_num, output_buffer.get());
    
    // Return the number of pages written in this run
    PageNumber pages_written = output_page_num - output_start_page_actual + 1;
    return pages_written;
}

void
ExternalSort::GenerateNewPass(std::vector<PageNumber>& new_run_boundaries) {
    new_run_boundaries.clear();
    
    size_t num_runs = m_run_boundaries.size();
    if (num_runs == 0) {
        return;
    }
    
    PageNumber cumulative_pages = 0;
    
    // Merge runs in groups of m_merge_ways
    for (size_t i = 0; i < num_runs; i += m_merge_ways) {
        size_t low_run = i;
        size_t high_run = std::min(i + m_merge_ways - 1, num_runs - 1);
        
        // Merge this group of runs
        PageNumber pages_in_merged_run = MergeInternalRuns(low_run, high_run, cumulative_pages);
        cumulative_pages += pages_in_merged_run;
        
        // Save the boundary for this merged run
        new_run_boundaries.push_back(cumulative_pages);
    }
    
    // Flush the output file
    m_file[m_current_pass]->Flush();
}

std::unique_ptr<ItemIterator>
ExternalSort::Sort(ItemIterator* input_iterator) {
    
    // Step 1: Sort initial runs
    SortInitialRuns(input_iterator);
    
    // End the scan on the input iterator
    input_iterator->EndScan();
    
    
    // If there are no runs or only one run, we're done
    if (m_run_boundaries.empty() || m_run_boundaries.size() == 1) {
        // Return an iterator over the sorted data in m_file[0]
        PageNumber total_pages = m_run_boundaries.empty() ? 0 : m_run_boundaries.back();
        PageNumber start_page = m_start_page[0];
        return absl::WrapUnique(new OutputIterator(m_file[0].get(), total_pages, start_page));
    }
    
    // Step 2: Repeatedly merge passes until we have only one run
    m_current_pass = 0;
    int pass_number = 1;
    
    while (m_run_boundaries.size() > 1) {
        
        // Switch to the other file for output
        m_current_pass = 1 - m_current_pass;
        
        // Generate a new pass by merging runs
        std::vector<PageNumber> new_run_boundaries;
        GenerateNewPass(new_run_boundaries);
        
        // Update run boundaries for the next iteration
        m_run_boundaries = std::move(new_run_boundaries);
        
        pass_number++;
    }
    
    // Return an iterator over the final sorted data
    PageNumber total_pages = m_run_boundaries.back();
    PageNumber start_page = m_start_page[m_current_pass];
    
    
    return absl::WrapUnique(new OutputIterator(m_file[m_current_pass].get(), total_pages, start_page));
}

ExternalSort::OutputIterator::OutputIterator(const File* tmpfile,
                                             PageNumber final_num_pages,
                                             PageNumber start_page)
: m_file(tmpfile)
, m_total_pages(final_num_pages)
, m_start_page(start_page)
, m_current_page_num(0)
, m_current_slot(INVALID_SID)
, m_page_buffer(nullptr)
, m_current_page(nullptr)
, m_at_valid_record(false)
{
    
    if (m_total_pages > 0) {
        m_page_buffer.reset(new char[PAGE_SIZE]);
        // Load the first page (at start_page)
        m_file->ReadPage(m_start_page, m_page_buffer.get());
        m_current_page = new VarlenDataPage(m_page_buffer.get());
        m_current_slot = m_current_page->GetMinSlotId() - 1; // Will be incremented in Next()
    }
}

ExternalSort::OutputIterator::~OutputIterator() {
    if (m_current_page) {
        delete m_current_page;
        m_current_page = nullptr;
    }
}

bool
ExternalSort::OutputIterator::Next() {
    if (m_total_pages == 0) {
        return false;
    }
    
    if (!m_current_page) {
        return false;
    }
    
    // Advance to the next slot
    m_current_slot++;
    
    // Search for the next valid record
    while (true) {
        // Check if current slot is within bounds and occupied
        if (m_current_slot <= m_current_page->GetMaxSlotId()) {
            if (m_current_page->IsOccupied(m_current_slot)) {
                m_at_valid_record = true;
                return true;
            }
            // Slot not occupied, try next slot
            m_current_slot++;
        } else {
            // Reached end of current page, move to next page
            m_current_page_num++;
            if (m_current_page_num >= m_total_pages) {
                // No more pages
                m_at_valid_record = false;
                return false;
            }
            
            // Load the next page (offset by start_page)
            PageNumber actual_page = m_start_page + m_current_page_num;
            m_file->ReadPage(actual_page, m_page_buffer.get());
            delete m_current_page;
            m_current_page = new VarlenDataPage(m_page_buffer.get());
            m_current_slot = m_current_page->GetMinSlotId();
        }
    }
}

const char*
ExternalSort::OutputIterator::GetCurrentItem(FieldOffset& p_reclen) {
    if (!m_at_valid_record || !m_current_page) {
        p_reclen = 0;
    return nullptr;
    }
    
    return m_current_page->GetRecordBuffer(m_current_slot, &p_reclen);
}

void
ExternalSort::OutputIterator::Rewind(uint64_t pos) {
    if (pos == 0) {
        // Rewind to the beginning (which is at m_start_page, not page 0!)
        m_current_page_num = 0;
        m_current_slot = INVALID_SID;
        m_at_valid_record = false;
        
        if (m_total_pages > 0) {
            if (!m_page_buffer) {
                m_page_buffer.reset(new char[PAGE_SIZE]);
            }
            // Read from m_start_page, not page 0!
            m_file->ReadPage(m_start_page, m_page_buffer.get());
            if (!m_current_page) {
                m_current_page = new VarlenDataPage(m_page_buffer.get());
            } else {
                delete m_current_page;
                m_current_page = new VarlenDataPage(m_page_buffer.get());
            }
            m_current_slot = m_current_page->GetMinSlotId() - 1; // Will be incremented in Next()
        }
    } else {
        // Decode the position (page_num and slot_id encoded in uint64_t)
        PageNumber target_page = static_cast<PageNumber>(pos >> 32);
        SlotId target_slot = static_cast<SlotId>(pos & 0xFFFFFFFF);
        
        if (target_page != m_current_page_num) {
            m_current_page_num = target_page;
            m_file->ReadPage(m_current_page_num, m_page_buffer.get());
            delete m_current_page;
            m_current_page = new VarlenDataPage(m_page_buffer.get());
        }
        
        m_current_slot = target_slot - 1; // Will be incremented in Next()
        m_at_valid_record = false;
    }
}

void
ExternalSort::OutputIterator::EndScan() {
    if (m_current_page) {
        delete m_current_page;
        m_current_page = nullptr;
    }
    m_page_buffer.reset();
    m_at_valid_record = false;
}

}
