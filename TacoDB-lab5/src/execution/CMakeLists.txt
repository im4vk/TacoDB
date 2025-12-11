# src/query/CMakeLists.txt

set(EXECUTION_LIB_SRC
	TableScanState.cpp
    SelectionState.cpp
    ProjectionState.cpp
    CartesianProductState.cpp
    TempTableState.cpp
    IndexScanState.cpp
    AggregationState.cpp
    SortState.cpp
    LimitState.cpp
    MergeJoinState.cpp
    IndexNestedLoopState.cpp
)

add_tdb_object_library(execution ${EXECUTION_LIB_SRC})

