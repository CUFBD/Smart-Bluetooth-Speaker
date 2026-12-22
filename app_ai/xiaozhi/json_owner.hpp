#pragma once
#include "cJSON.h"
#include <memory>

namespace speaker {
struct JsonDelete {
    void operator()(cJSON *node) const { cJSON_Delete(node); }
};
using Json = std::unique_ptr<cJSON, JsonDelete>;

inline auto serialize(const cJSON *node) {
    return std::unique_ptr<char, decltype(&cJSON_free)>(
        node ? cJSON_PrintUnformatted(node) : nullptr, cJSON_free);
}
} // namespace speaker
