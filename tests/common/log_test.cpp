#include "common/log.h"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

namespace {

struct Entry {
    logging::Level level;
    std::string tag;
    std::string message;
};

// Captures log output for one test, then restores the defaults.
class CapturedLog {
public:
    CapturedLog() {
        logging::set_sink(
            [this](logging::Level level, std::string_view tag, std::string_view message) {
                entries.push_back({level, std::string{tag}, std::string{message}});
            });
    }

    ~CapturedLog() {
        logging::set_sink({});
        logging::set_level(logging::Level::Info);
    }

    std::vector<Entry> entries;
};

} // namespace

TEST_CASE("log formats the tag and message") {
    CapturedLog log;

    logging::warn("ee", "unmapped read at {:#010x}", 0x1234);

    REQUIRE(log.entries.size() == 1);
    CHECK(log.entries[0].level == logging::Level::Warn);
    CHECK(log.entries[0].tag == "ee");
    CHECK(log.entries[0].message == "unmapped read at 0x00001234");
}

TEST_CASE("log drops messages below the current level") {
    CapturedLog log;
    logging::set_level(logging::Level::Warn);

    logging::info("ee", "dropped");
    logging::error("ee", "kept");

    REQUIRE(log.entries.size() == 1);
    CHECK(log.entries[0].message == "kept");
}

TEST_CASE("the off level drops everything") {
    CapturedLog log;
    logging::set_level(logging::Level::Off);

    logging::error("ee", "dropped");

    CHECK(log.entries.empty());
}
