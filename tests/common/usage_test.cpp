#include "common/usage.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

namespace {

std::string saved_census() {
    const auto path = std::filesystem::temp_directory_path() / "ps2emu_usage_test.tsv";
    REQUIRE(usage::save(path));
    std::ifstream file{path};
    std::string text{std::istreambuf_iterator<char>{file}, {}};
    std::filesystem::remove(path);
    return text;
}

} // namespace

TEST_CASE("The census counts uses, names each once, and adds threads together") {
    int named = 0;
    const auto note = [&named](u64 detail) {
        usage::note("test.census", detail, [&] {
            ++named;
            return detail == 1 ? std::string{"one"} : std::string{"two"};
        });
    };

    note(1); // Off: nothing is counted or named
    CHECK(named == 0);

    usage::enable();
    note(1);
    note(1);
    note(2);
    CHECK(named == 2);

    std::thread{[&] { note(2); }}.join();
    CHECK(named == 3); // Each thread names what it sees

    const std::string census = saved_census();
    CHECK(census.find("test.census\tone\t2\n") != std::string::npos);
    CHECK(census.find("test.census\ttwo\t2\n") != std::string::npos);
}
