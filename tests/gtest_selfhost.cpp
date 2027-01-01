/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The parts of the compiler that are written in Dorothy (selfhost/).
#include <gtest/gtest.h>

#include "dorothy_runner.hpp"

TEST(SelfhostTest, StringMapKeepsNamesApart) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/string_map.dorothy";
func main() -> int {
    let map: StringMap = StringMap();
    if (map.size() != 0 || map.has("") || map.remove("")) { return 1; }
    map.set("", 5);
    map.set("変数", -7);
    map.set("変", 8);
    if (map.get("", 0) != 5 || map.get("変数", 0) != -7 || map.get("変", 0) != 8) { return 2; }
    // Both names have the hash 3999357677.
    map.set("kckrwnf", 1);
    if (map.has("vxeashr")) { return 3; }
    map.set("vxeashr", 9000000000);
    if (map.get("kckrwnf", 0) != 1 || map.get("vxeashr", 0) != 9000000000) { return 5; }
    if (map.remove("kckrwnf") != 1 || map.has("kckrwnf")) { return 6; }
    if (map.get("vxeashr", 0) != 9000000000 || map.size() != 4) { return 7; }
    // A name made at run time is the same as a literal.
    let half: string = "vxe";
    if (map.get(half + "ashr", 0) != 9000000000) { return 8; }
    let names: Array<string> = map.sorted();
    if (names.length != 4) { return 9; }
    if (names[0] != "" || names[1] != "vxeashr" || names[2] != "変" || names[3] != "変数") { return 10; }
    return 0;
}
)"),
            0);
}

// Random changes, compared with a plain array that has one element for each name.
TEST(SelfhostTest, StringMapMatchesAnArray) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/string_map.dorothy";
func main() -> int {
    let map: StringMap = StringMap();
    var names: Array<string> = [];
    var want: Array<long> = [];
    var seed: long = 1; var step: int = 0; var i: int = 0; var at: int = 0; var size: int = 0;
    let letters: Array<string> = ["a", "b", "c", "d", "e", "f", "g", "h", "i", "j"];
    while (i < 1000) {
        names.push(letters[i / 100] + letters[(i / 10) % 10] + letters[i % 10]);
        want.push(-1);
        i = i + 1;
    }
    while (step < 40000) {
        seed = ((seed * 1664525) + 1013904223) % 4294967296;
        at = (seed / 65536) % 1000;
        // Mostly adds at first and mostly removes at the end, so that the table fills and empties.
        if (((seed / 256) % 40000) > step) {
            if (want[at] < 0) { size = size + 1; }
            want[at] = step;
            map.set(names[at], step);
        } else {
            if (map.remove(names[at]) != (want[at] >= 0)) { return 1; }
            if (want[at] >= 0) { size = size - 1; }
            want[at] = -1;
        }
        if (map.size() != size) { return 2; }
        if ((step % 1000) == 0) {
            let sorted: Array<string> = map.sorted();
            if (sorted.length != size) { return 3; }
            i = 0; at = 0;
            while (i < 1000) {
                if (map.get(names[i], -1) != want[i]) { return 4; }
                if (map.has(names[i]) != (want[i] >= 0)) { return 5; }
                // names is in order.
                if (want[i] >= 0) { if (sorted[at] != names[i]) { return 6; } at = at + 1; }
                i = i + 1;
            }
        }
        step = step + 1;
    }
    return 0;
}
)"),
            0);
}
