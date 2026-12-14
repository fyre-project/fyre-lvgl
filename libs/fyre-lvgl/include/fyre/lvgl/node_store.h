#pragma once

#include "fyre/bridge/node_store.hpp"

namespace fyre::lvgl {

// Strictly unidirectional, transactional, iterative document mirror provided by shared fyre-bridge-cpp v0.3.0.
using FyreNode = bridge::FyreNode;
using FyreNodeSnapshot = bridge::FyreNodeSnapshot;
using CommitApplyStatus = bridge::CommitApplyStatus;
using CommitApplyResult = bridge::CommitApplyResult;
using ScrollRequest = bridge::ScrollRequest;
using FyreNodeStore = bridge::NodeStore;

} // namespace fyre::lvgl
