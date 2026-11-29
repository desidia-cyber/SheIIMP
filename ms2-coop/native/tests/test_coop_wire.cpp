// Unit tests for src\coop_wire.h.  Engine-free: builds and runs without the game.
#include "coop_wire.h"

#include <cstdio>
#include <string>

using namespace coop::wire;

static int g_fail = 0;
static int g_ok = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (cond) ++g_ok;                                            \
        else { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)

static double Num(const std::string& l, const char* k, double def = -999.0) {
    double v = def;
    return KvNum(l, k, &v) ? v : def;
}
static std::string Sec(const std::string& l, const char* k) {
    std::string s;
    return Section(l, k, &s) ? s : std::string("<none>");
}
static std::string Str(const std::string& l, const char* k) {
    std::string s;
    return KvStr(l, k, &s) ? s : std::string("<none>");
}

int main() {
    // the ordinary packet
    const std::string p =
        "{\"t\":\"p\",\"id\":\"A\",\"sq\":42,\"ses\":2147483647,\"x\":1.50,\"y\":-2.00,"
        "\"anim\":\"idle\",\"wpns\":[\"a\",[1,2]],\"pd\":0.250,\"hit\":[[1,\"k\",3.0]]}";
    CHECK(Num(p, "sq") == 42);
    CHECK(Num(p, "ses") == 2147483647.0);
    CHECK(Num(p, "x") == 1.5);
    CHECK(Num(p, "y") == -2.0);
    CHECK(Num(p, "pd") == 0.25);
    CHECK(Str(p, "anim") == "idle");
    CHECK(Sec(p, "wpns") == "[\"a\",[1,2]]");
    CHECK(Sec(p, "hit") == "[[1,\"k\",3.0]]");
    CHECK(Num(p, "missing") == -999.0);
    CHECK(Sec(p, "missing") == "<none>");

    // a value that is not an array must not borrow the next array
    CHECK(Sec("{\"zn\":\"map\",\"ws\":[1]}", "zn") == "<none>");
    CHECK(Sec("{\"a\":5,\"b\":[1]}", "a") == "<none>");

    // the top-level member wins over a nested one and over a string value
    CHECK(Num("{\"o\":{\"x\":7},\"x\":3}", "x") == 3);
    CHECK(Num("{\"name\":\"x\",\"x\":4}", "x") == 4);
    CHECK(Str("{\"l\":\"say \\\"wpn\\\":\\\"no\\\"\",\"wpn\":\"yes\"}", "wpn") == "yes");
    CHECK(Sec("{\"o\":{\"hit\":[9]},\"hit\":[1]}", "hit") == "[1]");
    // nested only is still found
    CHECK(Num("{\"o\":{\"deep\":7}}", "deep") == 7);
    // a stray quote that unbalances the walk falls back to the plain search
    CHECK(Num("{\"bad\":\"a\"b\",\"x\":9}", "x") == 9);
    // spaces around the colon
    CHECK(Num("{\"x\" : 8}", "x") == 8);

    // numbers that are not finite are refused
    CHECK(Num("{\"x\":1e999}", "x") == -999.0);
    CHECK(Num("{\"x\":-}", "x") == -999.0);

    // sanitising
    {
        std::string l = "{\"x\":nan,\"y\":-nan(ind),\"z\":inf,\"h\":[[1,-inf,2,nan]],\"s\":\"nan,inf\"}";
        const int n = SanitizeNonFinite(l);
        CHECK(n == 5);
        CHECK(l == "{\"x\":0,\"y\":0,\"z\":0,\"h\":[[1,0,2,0]],\"s\":\"nan,inf\"}");
    }
    {
        // names that merely contain the letters are left alone
        std::string l = "{\"zn\":\"Infirmary\",\"k\":[\"nanite\",\"info\"],\"x\":1}";
        const std::string before = l;
        CHECK(SanitizeNonFinite(l) == 0);
        CHECK(l == before);
    }

    std::printf("coop_wire: %d ok, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
