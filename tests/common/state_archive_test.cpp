#include "common/state_archive.h"

#include <catch2/catch_test_macros.hpp>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace {

struct Plain {
    u32 number = 0;
    bool flag = false;
    std::optional<u64> maybe;
};

struct Fields {
    u32 number = 0;
    std::vector<u16> list;
    std::deque<u8> queue;
    std::string text;
    Plain plain;
    std::vector<std::string> names;

    void serialize(StateArchive& archive) { archive(number, list, queue, text, plain, names); }
};

} // namespace

TEST_CASE("the same function saves and loads every kind of field") {
    Fields saved{7, {1, 2, 3}, {4, 5}, "hello", {9, true, 11}, {"a", "bc"}};
    Fields loaded;

    StateArchive writer = StateArchive::for_saving();
    writer(saved);
    const std::vector<u8> bytes = writer.take_bytes();

    StateArchive reader = StateArchive::for_loading(bytes);
    reader(loaded);

    CHECK(reader.loading());
    CHECK(reader.at_end());
    CHECK(loaded.number == 7);
    CHECK(loaded.list == saved.list);
    CHECK(loaded.queue == saved.queue);
    CHECK(loaded.text == "hello");
    CHECK(loaded.plain.number == 9);
    CHECK(loaded.plain.flag);
    CHECK(loaded.plain.maybe == 11);
    CHECK(loaded.names == saved.names);
}

TEST_CASE("loading too little data is an error, not a guess") {
    u32 value = 1;
    StateArchive writer = StateArchive::for_saving();
    writer(value);
    const std::vector<u8> bytes = writer.take_bytes();

    u64 wider = 0;
    StateArchive reader = StateArchive::for_loading(bytes);

    CHECK_THROWS_AS(reader(wider), StateError);
}

TEST_CASE("a section that doesn't match names what was expected") {
    StateArchive writer = StateArchive::for_saving();
    writer.section("first");
    const std::vector<u8> bytes = writer.take_bytes();

    StateArchive reader = StateArchive::for_loading(bytes);

    CHECK_THROWS_AS(reader.section("second"), StateError);
}

TEST_CASE("a list longer than the state is an error, not an allocation") {
    u64 huge = u64{1} << 60;
    StateArchive writer = StateArchive::for_saving();
    writer(huge);
    const std::vector<u8> bytes = writer.take_bytes();

    std::vector<u8> list;
    StateArchive reader = StateArchive::for_loading(bytes);

    CHECK_THROWS_AS(reader(list), StateError);
}
