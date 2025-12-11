#ifndef INDEX_BTREE_BTREE_H
#define INDEX_BTREE_BTREE_H

#include "tdb.h"

#include "catalog/IndexDesc.h"
#include "index/BulkLoadIterator.h"
#include "index/Index.h"
#include "index/IndexKey.h"
#include "storage/Record.h"
#include "storage/FileManager.h"

namespace taco {

/*!
 * A B-tree stored in the persistent files. Logically the tree is a map of key,
 * record ID pairs that has one-to-one correspondence to the heap file records
 * in some table. The key is a record payload that only consists of the key
 * columns as defined by the key schema, extracted from a heap tuple, and the
 * record ID is that of the heap tuple in the table (which you may think of as
 * a pointer into the table).
 *
 * Internally, B-tree considers each (key, recid) pair as the key as a whole.
 * Meaning, two pairs with the same key but different record ids are considered
 * different by the B-tree. Duplicate (key, recid) pair must not appear at the
 * same time in a B-tree index. This ensures all the pairs are unique within
 * the index and we can uniquely identify each indexed item in the tree (which
 * makes updating and iteration meaningful).
 *
 * The tree consists of several levels of internal pages and a level of leaf
 * pages. Each page is managed as a VarlenDataPage. The pages on the same level
 * are linked as a double-linked list through the their page headers
 * `BTreePageHeaderData`. Note that this header is stored in the user data area
 * of the VarlenDataPage rather than the beginning of the page.
 *
 * For the leaf pages, each (key, recid) pair is stored as a single record,
 * which consists of a header `BTreeLeafRecordHeaderData` at the beginning and
 * the actual key payload immediately following the header. We store the recid
 * in the header instead of the payload. All the records are sorted by key and
 * record id lexicographically (see BTreeTupleCompare() for details).
 *
 * For internal pages, it stores the the child page links and separator keys as
 * internal records. Each internal records consists of a header
 * `BTreeInternalRecordHeaderData` at the beginning and the separator key's
 * payload immediately follows, with the exception of the very first internal
 * record on an internal page (see below). Note that, we store the child page
 * number and the heap record id in the header rather than in the payload. The
 * first internal record on an internal page only has a header
 * `BTreeInternalRecordHeaderData` without any payload following that,
 * and its heap record id is undefined (meaning we should never use its value).
 * The first internal record is assumed to be smaller than any other internal
 * record and/or (key, recid) pairs. All the remaining records are sorted by
 * the key and heap record id lexicographically (i.e., its key is negative
 * infinity in all fields). For an internal record with key k_i, heap record id
 * recid_i, and child page number c_i, let k_{i+1}, recid_{i+1} be the key and
 * the heap record id in the internal record after it (if any), the subtree
 * c_i points to should contain and may only contain (key, recid) pairs such
 * that (k_{i}, recid_{i}) <= (key, recid) < (k_{i+1}, recid_{i+1}). This (key,
 * recid) pair range is said to be covered by the subtree.
 *
 */
class BTree: public Index {
public:
    class Iterator;

    static void Initialize(const IndexDesc *idxdesc);

    static std::unique_ptr<BTree> Create(
        std::shared_ptr<const IndexDesc> idxdesc);

    virtual ~BTree();

    void BulkLoad(BulkLoadIterator &iter) override;

    bool InsertKey(const IndexKey *key, RecordId recid) override;

    bool DeleteKey(const IndexKey *key, RecordId &recid) override;

    std::unique_ptr<Index::Iterator> StartScan(const IndexKey *lower,
                                               bool lower_isstrict,
                                               const IndexKey *upper,
                                               bool upper_isstrict) override;

    class Iterator: public Index::Iterator {
    public:
        Iterator(BTree* btree,
                const IndexKey *lower,
                bool lower_isstrict,
                const IndexKey *upper,
                bool upper_isstrict);

        ~Iterator() {
            EndScan();
        }

        bool Next() override;

        bool IsAtValidItem() override;

        const Record& GetCurrentItem() override;

        RecordId GetCurrentRecordId() override;

        void EndScan() override;

    private:
        const IndexKey* m_lower;
        bool m_lower_isstrict;
        const IndexKey* m_upper;
        bool m_upper_isstrict;
        
        FileId m_fid;
        PageNumber m_current_pid;
        SlotId m_current_slotid;
        BufferId m_current_bufid;
        char* m_current_page_buf;
        bool m_is_valid;
        bool m_scan_ended;
        
        Record m_current_record;
        
        // Helper methods
        bool CheckUpperBound(const char* key_payload, RecordId recid);
        void UnpinCurrentPage();
    };

    // declare the gtest fixture as a friend class
    friend class TestBTree;
    friend class Iterator;

private:
    /*!
     * Private constructor - use BTree::Create() to create instances.
     */
    explicit BTree(std::shared_ptr<const IndexDesc> idxdesc);
};

}   // namespace taco

#endif      // INDEX_BTREE_BTREE_H
