/*!
 * @file
 * Minimal definitions for missing Abseil flags that are referenced but not defined.
 * This is a compatibility fix for the lab environment.
 */

#include <absl/flags/flag.h>

// Placeholder flag for sorting functionality  
ABSL_FLAG(int32_t, sort_nways, 4,
          "Number of ways for external sorting algorithms");

// Placeholder flag for B-tree rebalancing functionality
ABSL_FLAG(bool, btree_enable_rebalancing_pages, true,
          "Whether to enable B-tree page rebalancing");
