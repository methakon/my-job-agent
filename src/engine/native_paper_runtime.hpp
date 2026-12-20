#pragma once
#include <memory>
class RoadmapDbClient;
// Starts PAPER-only orchestration. No broker order API is referenced by this path.
void start_native_paper_runtime(std::shared_ptr<RoadmapDbClient> db);
