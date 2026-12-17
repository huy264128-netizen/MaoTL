#pragma once

#include <stddef.h>

#ifdef __cplusplus
namespace maotl {
  struct dynamic_reflection_info;
}
using maotl_dynamic_reflection_info = maotl::dynamic_reflection_info;
extern "C" {
#else
#include <stdbool.h>
typedef struct maotl_dynamic_reflection_info maotl_dynamic_reflection_info;
#endif

// Writes up to capacity names and returns the total number of queryable
// classes. Pass NULL to count only. Name strings are owned by the registry.
size_t maotl_get_reflectable_names(const char **names, size_t capacity);

// Look up a registered class by name. Returns NULL if missing or ambiguous.
const maotl_dynamic_reflection_info *
maotl_get_reflectable_info(const char *name);

// Alias for maotl_get_reflectable_info.
const maotl_dynamic_reflection_info *maotl_find_reflectable(const char *name);

// The name must identify one method. The caller supplies its exact entry ABI.
// Returns the address of the live function pointer (Fp *), or NULL.
void *maotl_get_method_slot(const char *name,
                            const maotl_dynamic_reflection_info *info);
bool maotl_replace_method(const char *name,
                          const maotl_dynamic_reflection_info *info,
                          void *replacement);
// previous points to a separate Fp variable, filled before replacement runs.
bool maotl_replace_method_with_previous(
    const char *name, const maotl_dynamic_reflection_info *info,
    void *replacement, void *previous);
// Reset directly to the original implementation. False if already original.
bool maotl_restore_method(const char *name,
                          const maotl_dynamic_reflection_info *info);

#ifdef __cplusplus
}
#endif
