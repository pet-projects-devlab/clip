#pragma once

#include "database.hpp"

#include <functional>
#include <vector>

namespace clip {

inline constexpr qint64 clipApplicationId = 0x436C6970; // "Clip"

// Step n turns a file of version n into one of version n + 1.
using SchemaStep = std::function<void(Database&)>;
using SchemaSteps = std::vector<SchemaStep>;

const SchemaSteps& schemaSteps();

// Brings the file to the version of the last step, each step in its own transaction.
void upgradeSchema(Database& db, const SchemaSteps& steps);

} // namespace clip
