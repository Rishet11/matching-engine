// The list of engine implementations every behavioural test runs against.
#pragma once

#include <gtest/gtest.h>

#include "me/engines.hpp"

using EngineTypes = ::testing::Types<me::ReferenceEngine, me::VariantA, me::VariantB, me::VariantC, me::VariantD,
                                     me::VariantE, me::VariantBandedTiny>;
