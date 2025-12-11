# Bulk Load Debug Test Documentation

## Overview

This test suite verifies that the B-Tree bulk loading implementation meets all requirements:

1. **Load Factor**: 70-90% page utilization
2. **Performance**: Efficient bulk loading times
3. **Correctness**: Proper record sorting and B-tree structure

## Running the Tests

### Quick Run
```bash
chmod +x run_bulk_load_debug.sh
./run_bulk_load_debug.sh
```

### Manual Build and Run
```bash
cd build
cmake --build . --target TestBulkLoadDebug
./tests/index/btree/TestBulkLoadDebug
```

### Run Specific Test
```bash
./tests/index/btree/TestBulkLoadDebug --gtest_filter="*TestLoadFactorSmall"
```

## Test Cases

### 1. TestLoadFactorSmall
- **Purpose**: Verify load factor with 200 records
- **Expected**: 2-3 leaf pages, 70-90% load factor
- **What to Check**:
  - Average load factor between 0.70 and 0.90
  - At most 1 page below 70% (the last page)
  - Zero pages above 90%
  - All records properly sorted

### 2. TestLoadFactorLarge
- **Purpose**: Verify performance with 10,000 records
- **Expected**: Complete in < 100ms
- **What to Check**:
  - Bulk load time under 100,000 microseconds
  - Load factor still 70-90%
  - All records present and sorted

### 3. TestDetailedLoadFactors
- **Purpose**: Print page-by-page load factors for analysis
- **Expected**: Visual inspection of load distribution
- **What to Check**:
  - Most pages around 80%
  - Last page may be lower (70%+)
  - No pages at 100% (indicates bug)

## Understanding Output

### Success Example
```
[PERF] Bulk load time for 200 records: 850 us
[STATS] Leaf pages: 3
[STATS] Internal pages: 0
[STATS] Total records: 200
[STATS] Avg load factor: 0.82
[STATS] Min load factor: 0.74
[STATS] Max load factor: 0.87
[STATS] Pages below 70%: 0
[STATS] Pages above 90%: 0
```

### Failure Example (Current Bug)
```
[PERF] Bulk load time for 200 records: 6500 us  ← TOO SLOW
[STATS] Leaf pages: 1
[STATS] Internal pages: 0
[STATS] Total records: 200
[STATS] Avg load factor: 1.00  ← 100% FULL (BUG!)
[STATS] Min load factor: 1.00
[STATS] Max load factor: 1.00
[STATS] Pages below 70%: 0
[STATS] Pages above 90%: 1  ← BAD!
```

## What Each Metric Means

### Load Factor Calculation
```
Load Factor = (Used Bytes) / PAGE_SIZE

Used Bytes = PageHeaderData +
             VarlenDataPageHeader + 
             BTreePageHeaderData +
             (Slot Array Size) +
             (Sum of all record sizes)
```

### Target Values
- **Average Load Factor**: 75-85% is ideal (0.75-0.85)
- **Min Load Factor**: Should be ≥ 70% except possibly last page
- **Max Load Factor**: Should be ≤ 90%
- **Pages Below 70%**: At most 1-2 (leaf level last page, internal level last page)
- **Pages Above 90%**: Should be 0

### Performance Targets
- **200 records**: < 2ms (2,000 us)
- **10,000 records**: < 100ms (100,000 us)
- **Large datasets**: Should scale linearly

## Common Issues

### Issue 1: Load Factor = 100%
**Symptom**: `avg_lf: 1.00`, `pages_above_90% > 0`
**Cause**: Test insert approach modifies page during testing
**Fix**: Calculate free space before inserting, don't use test inserts

### Issue 2: Too Slow
**Symptom**: Bulk load time 5-10x higher than limit
**Cause**: Inefficient page filling strategy or too many buffer operations
**Fix**: Batch operations, reduce read/write cycles

### Issue 3: Records Not Sorted
**Symptom**: Test failure in `VerifySortedOrder`
**Cause**: External sort not working, or incorrect separator keys
**Fix**: Verify comparison function, check internal node structure

### Issue 4: Many Pages Below 70%
**Symptom**: `pages_below_70% > 2`
**Cause**: Starting new pages too early
**Fix**: Adjust space threshold to allow pages to fill more

## Debugging Tips

1. **Run TestDetailedLoadFactors first**: See the load distribution
2. **Check first few pages**: Should all be 75-85% except last
3. **Look for patterns**: If all pages ~50%, threshold is too low
4. **Time individual operations**: Add timing around external sort vs tree building
5. **Count buffer operations**: Excessive pins/unpins slow things down

## Next Steps After Tests Pass

Once all three debug tests pass:
1. Run official tests: `ctest -R BTreeBulkLoad`
2. Check performance on larger datasets
3. Verify with different data types (VARCHAR, composite keys)
4. Test edge cases (empty index, single record, etc.)

