#!/bin/bash
# Script to build and run the bulk load debug test

set -e

echo "========================================="
echo "Building Bulk Load Debug Test..."
echo "========================================="

cd build
cmake --build . --target TestBulkLoadDebug -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)

echo ""
echo "========================================="
echo "Running Tests..."
echo "========================================="
echo ""

# Run the test with verbose output
./tests/index/btree/TestBulkLoadDebug --gtest_color=yes

echo ""
echo "========================================="
echo "Test Complete!"
echo "========================================="

