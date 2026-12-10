#pragma once
#include <eda/api/Types.h>
namespace eda {
// Scope identity only. Callers must separately validate contracts, authority and evidence.
inline bool SameProScope(const Json& left, const Json& right) {
    if (!left.is_object() || !right.is_object()) return false;
    for (const char* key : {"snapshot_id", "target_id"}) {
        const auto a = left.find(key), b = right.find(key);
        if (a == left.end() || b == right.end() || !a->is_string() || !b->is_string() ||
            a->get_ref<const std::string&>().empty() || b->get_ref<const std::string&>().empty() || *a != *b)
            return false;
    }
    return true;
}
}
