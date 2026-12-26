#include <catch2/catch_test_macros.hpp>

#include "orbipulse/version.hpp"

TEST_CASE("version string matches semantic version constants", "[smoke]") {
  REQUIRE(orbipulse::version_string() == "1.0.0");
  REQUIRE(orbipulse::kVersionMajor == 1);
  REQUIRE(orbipulse::kVersionMinor == 0);
  REQUIRE(orbipulse::kVersionPatch == 0);
}
