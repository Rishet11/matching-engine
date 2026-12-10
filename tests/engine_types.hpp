// The list of engine implementations every behavioural test runs against.
#pragma once

#include <gtest/gtest.h>

#include "me/reference_engine.hpp"

using EngineTypes = ::testing::Types<me::ReferenceEngine>;
