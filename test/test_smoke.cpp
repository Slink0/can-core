#include <gtest/gtest.h>
#include "can_core_pkg/version.hpp"
TEST(Smoke, Links) { EXPECT_STREQ(can_core::version(), "0.1.0"); }
