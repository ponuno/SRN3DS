/* Host test: the exact-hash catalogue of emitted-but-not-certified PICA VS
 * plans (`source/d3d9_pica_vs_plan_table.inc`).
 *
 * The host slice creates 112 distinct vertex shaders from
 * `shadersfx\shaders001.fxp`/`shaders002.fxp` that the runtime used to refuse
 * with a `menu.generic.vs` *structural* reason.  110 of them already own an
 * `emitted-verified` PICA VS plan that the pack left `draw_enabled: 0`.  Those
 * hashes now resolve to a named plan row instead: creation is not a structural
 * refusal, and the draw gate refuses by name.
 *
 * What this test pins:
 *   - every row is readable, has a 64-hex key and a non-empty named reason;
 *   - lookup is exact (one flipped hex digit misses);
 *   - a catalogue row is never returned by the executable `d9_pica_vs_lookup`;
 *   - the measured split (6 ui / 36 lighting / 68 skinning) is unchanged;
 *   - the five GFx StartMenu vertex programs stay executable, not catalogued;
 *   - the two census hashes without a pack plan are in neither table.
 */

#include "d3d9_pica_vs.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

static int hex64(const char *text) {
    if (!text || strlen(text) != 64) return 0;
    for (unsigned i = 0; i < 64; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

/* The five GFx StartMenu vertex programs measured at caller 0x00f8838c. */
static const char *const gfx_menu_vs[] = {
    "0975cc503f63d9b1a1a36f8886a34043742e9a13f4a351e203d5dbd33b3f95ce",
    "264c20659a094788a9f7c7f53e7626fc5f6a07613894c150510ffb5a3066be39",
    "4999d5438e8c77582097cf86894f5788168cbd9ece1e0957ecd376d3314ce6db",
    "6186c545f488d0f84789cf3e0ca55d0fd87f37c2091f87239f5dccf7afc404a0",
    "73904d3f32bd5eec48ec5b758e1cd100d7e3f750a1cce98cbdb5c69679f3b610",
};

/* UI/2D members of the rejection census (all varying-envelope approximations). */
static const char *const ui_2d[] = {
    "08865907d27f8eaf21be2b1427a20edae7fcce0311487f24117ebce6a2e7d66a",
    "1ad8dc737349795ab2bb568eff07b852cd8cfa745a42be78f919869da16dfd7a",
    "5c07ca86a095390221f83bf4d939d3d4a7c85452a19fe6850e590f83a38aded5",
    "a17a0ba3a8cea251e4423f353a009f11c044485978cb9dee7b707a9c35992070",
    "d1755075ec60ae08591a1ff591657b2800a15b05d2a64055e806b5109c648317",
    "e990aea3825b7434295e4405a2d5573106ff5f633f2f1f83a6eadd9b89d53f4c",
};

/* Census hashes with no pack plan: they must stay named create refusals. */
static const char *const unclaimed[] = {
    "77791fefebc7dcd2f8186991dacd5ec00df4d13493a082cd18b2fee22043cfe7",
    "af90fa2cb7814fe41d3ef1c77cd14d52e43e1a2470353f4dd138d51b79f4b3b1",
};

int main(void) {
    unsigned count = d9_pica_vs_plan_count();
    CHECK(count == 110, "census catalogue holds all 110 planned rejections");
    CHECK(d9_pica_vs_plan_at(count) == NULL, "index past the end is NULL");

    unsigned ui = 0, lighting = 0, skinning = 0;
    for (unsigned i = 0; i < count; ++i) {
        const D9PicaVsPlan *p = d9_pica_vs_plan_at(i);
        CHECK(p != NULL, "catalogue row is readable");
        if (!p) continue;
        CHECK(p->id && p->id[0], "row names its pack plan id");
        CHECK(hex64(p->sha256), "row key is 64 lower-case hex");
        CHECK(p->pack && p->pack[0], "row names its pack");
        CHECK(p->kind && strcmp(p->kind, "pica_vs") == 0,
              "row keeps the pack manifest class pica_vs");
        CHECK(p->quality && (!strcmp(p->quality, "exact") ||
                             !strcmp(p->quality, "approx")),
              "row keeps the pack emission quality");
        CHECK(p->reason && p->reason[0], "row carries a named refusal reason");
        CHECK(d9_pica_vs_plan_lookup(p->sha256) == p,
              "exact-hash lookup returns the same row");
        CHECK(d9_pica_vs_lookup(p->sha256) == NULL,
              "a non-certified plan is never an executable program");
        if (!p->pack) continue;
        if (!strcmp(p->pack, "ui")) ++ui;
        else if (!strcmp(p->pack, "lighting")) ++lighting;
        else if (!strcmp(p->pack, "skinning")) ++skinning;
        else CHECK(0, "unexpected pack name");
    }
    CHECK(ui == 6, "6 UI/2D hashes");
    CHECK(lighting == 36, "36 lighting (3D scene) hashes");
    CHECK(skinning == 68, "68 skinned hashes");

    /* Exact-hash selection: one changed nibble must miss. */
    if (count) {
        char mutated[65];
        snprintf(mutated, sizeof mutated, "%s", d9_pica_vs_plan_at(0)->sha256);
        mutated[7] = mutated[7] == '0' ? '1' : '0';
        CHECK(d9_pica_vs_plan_lookup(mutated) == NULL,
              "a changed hash is not a catalogue hit");
    }
    CHECK(d9_pica_vs_plan_lookup(NULL) == NULL, "NULL key misses");
    CHECK(d9_pica_vs_plan_lookup("0c652cc5") == NULL, "short key misses");

    for (unsigned i = 0; i < sizeof ui_2d / sizeof ui_2d[0]; ++i) {
        const D9PicaVsPlan *p = d9_pica_vs_plan_lookup(ui_2d[i]);
        CHECK(p && !strcmp(p->pack, "ui"), "measured UI/2D hash is catalogued");
        CHECK(p && strstr(p->reason, "approximation") != NULL,
              "UI/2D row names its varying-envelope approximation");
    }
    for (unsigned i = 0; i < sizeof gfx_menu_vs / sizeof gfx_menu_vs[0]; ++i) {
        CHECK(d9_pica_vs_lookup(gfx_menu_vs[i]) != NULL,
              "GFx StartMenu VS stays an executable program");
        CHECK(d9_pica_vs_plan_lookup(gfx_menu_vs[i]) == NULL,
              "GFx StartMenu VS is not a non-certified plan");
    }
    for (unsigned i = 0; i < sizeof unclaimed / sizeof unclaimed[0]; ++i) {
        CHECK(d9_pica_vs_plan_lookup(unclaimed[i]) == NULL,
              "hash without a pack plan is not catalogued");
        CHECK(d9_pica_vs_lookup(unclaimed[i]) == NULL,
              "hash without a pack plan is not executable");
    }

    /* The catalogue is a separate tier: it adds no executable program. */
    CHECK(d9_pica_vs_count() == 44,
          "executable catalog is unchanged (3 skin + 5 menu + 17 ui + "
          "10 contract + 6 blit + 2 wide + 1 menu3d)");

    printf("pica_vs_plan_catalog: %d checks, %d failures (%u plans: "
           "%u ui / %u lighting / %u skinning)\n",
           checks, failures, count, ui, lighting, skinning);
    return failures ? 1 : 0;
}
