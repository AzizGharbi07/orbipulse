#include <catch2/catch_test_macros.hpp>

#include "orbipulse/version.hpp"

TEST_CASE("version string matches semantic version constants", "[smoke]") {
  REQUIRE(orbipulse::version_string() == "0.1.0");
  REQUIRE(orbipulse::kVersionMajor == 0);
  REQUIRE(orbipulse::kVersionMinor == 1);
  REQUIRE(orbipulse::kVersionPatch == 0);
}
