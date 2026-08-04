// Invariant and behavior tests for the taglens core library.
#include <cstdio>
#include <string>
#include <vector>

#include "core.hpp"

using namespace taglens;

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
            failures++;                                                   \
        }                                                                 \
    } while (0)

#define CHECK_THROWS(expr)                                                          \
    do {                                                                            \
        bool thrown = false;                                                        \
        try {                                                                       \
            expr;                                                                   \
        } catch (const TagError&) {                                                 \
            thrown = true;                                                          \
        }                                                                           \
        if (!thrown) {                                                              \
            printf("FAIL %s:%d  expected TagError: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                             \
        }                                                                           \
    } while (0)

static bool contains(const std::vector<std::string>& v, const std::string& x) {
    for (const auto& s : v)
        if (s == x) return true;
    return false;
}

int main() {
    Store s;
    const std::string A = s.createSystem("A").id;

    // nodes & is-edges: implication closure
    const std::string item = s.addNode(A, "fanart.png", "e:/x.png").id;
    const std::string samus = s.addNode(A, "character:samus").id;
    const std::string metroid = s.addNode(A, "series:metroid").id;
    const std::string nintendo = s.addNode(A, "company:nintendo").id;
    s.addEdge(samus, metroid, Kind::Is);
    s.addEdge(metroid, nintendo, Kind::Is);
    s.addEdge(item, samus, Kind::Is);
    {
        auto eff = s.effectiveTags(item);
        CHECK(eff.count(samus) == 1);
        CHECK(eff.count(metroid) == 1);
        CHECK(eff.count(nintendo) == 1);
    }

    // cycle rejection
    CHECK_THROWS(s.addEdge(nintendo, samus, Kind::Is));
    CHECK_THROWS(s.addEdge(samus, samus, Kind::Is));

    // duplicates and cross-system edges rejected
    CHECK_THROWS(s.addEdge(samus, metroid, Kind::Is));
    const std::string B = s.createSystem("B", false).id;
    const std::string bNode = s.addNode(B, "b-node").id;
    CHECK_THROWS(s.addEdge(bNode, samus, Kind::Is));

    // as: alias chain, out-degree limit, alias cycles, projected cycles
    const std::string alias1 = s.addNode(A, "rei ayanami").id;
    const std::string canon1 = s.addNode(A, "ayanami rei").id;
    s.addEdge(alias1, canon1, Kind::As);
    CHECK(s.canonical(alias1) == canon1);
    const std::string other = s.addNode(A, "other-tag").id;
    CHECK_THROWS(s.addEdge(alias1, other, Kind::As));   // out-degree > 1
    CHECK_THROWS(s.addEdge(canon1, alias1, Kind::As));  // alias cycle
    const std::string x = s.addNode(A, "x").id;
    const std::string y = s.addNode(A, "y").id;
    s.addEdge(x, y, Kind::Is);
    CHECK_THROWS(s.addEdge(y, x, Kind::As));  // alias merge would close an is-loop

    // both alias spellings are searchable
    const std::string item2 = s.addNode(A, "evafan.png").id;
    s.addEdge(item2, alias1, Kind::Is);
    CHECK(contains(s.query(A, "\"ayanami rei\""), item2));
    CHECK(contains(s.query(A, "\"rei ayanami\""), item2));

    // query language
    CHECK(contains(s.query(A, "series:*"), item));
    CHECK(contains(s.query(A, "series:*"), samus));  // a tag is an entity too
    CHECK(!contains(s.query(A, "-series:*"), item));
    CHECK(contains(s.query(A, "series:* OR \"ayanami rei\""), item2));
    CHECK(contains(s.query(A, "name:character:*"), samus));
    CHECK(contains(s.query(A, "has:ref"), item));
    CHECK(!contains(s.query(A, "has:ref"), samus));
    CHECK(contains(s.query(A, "(series:* OR is:untagged) -name:*.png"), samus));
    CHECK_THROWS(s.query(A, "(unclosed"));

    // provenance: inferred edges are dropped by assertedOnly / minConfidence
    const std::string item3 = s.addNode(A, "clip.mp4").id;
    s.addEdge(item3, samus, Kind::Is, "model:demo@1", 0.6);
    CHECK(contains(s.query(A, "character:samus"), item3));
    CHECK(!contains(s.query(A, "character:samus", true), item3));
    CHECK(!contains(s.query(A, "character:samus", false, 0.9), item3));
    CHECK(contains(s.query(A, "character:samus", false, 0.5), item3));

    // collections: query base + manual patch, patch wins
    const std::string col = s.createCollection(A, "c1", "series:*").id;
    CHECK(contains(s.materialize(col), item));
    s.patchCollection(col, item, -1);
    CHECK(!contains(s.materialize(col), item));
    const std::string loner = s.addNode(A, "loner").id;
    s.patchCollection(col, loner, 1);
    CHECK(contains(s.materialize(col), loner));
    s.patchCollection(col, loner, 0);
    CHECK(!contains(s.materialize(col), loner));

    // fork isolation: mutating the fork leaves the source untouched
    const std::string F = s.forkSystem(A, "A2").id;
    CHECK(s.query(F, "series:*").size() == s.query(A, "series:*").size());
    std::string fSamus;
    for (const auto& n : s.nodesOf(F))
        if (n.label == "character:samus") fSamus = n.id;
    CHECK(!fSamus.empty());
    s.deleteNode(fSamus);
    CHECK(contains(s.query(A, "character:samus"), item));

    // promote: closure travels, labels dedupe, inferred edges stay behind
    const std::string C = s.createSystem("C", false).id;
    s.promote(A, {item}, C, true, false);
    {
        // both the item and character:samus itself carry series:metroid —
        // a tag is an entity too
        auto ids = s.query(C, "series:metroid");
        CHECK(ids.size() == 2);
        bool hasFanart = false;
        for (const auto& id : ids)
            if (s.node(id)->label == "fanart.png") hasFanart = true;
        CHECK(hasFanart);
    }
    s.promote(A, {item}, C, true, false);  // idempotent by label
    {
        int cnt = 0;
        for (const auto& n : s.nodesOf(C))
            if (n.label == "character:samus") cnt++;
        CHECK(cnt == 1);
    }
    s.promote(A, {item3}, C, true, false);  // its only tag edge is inferred
    {
        auto ids = s.query(C, "name:clip.mp4");
        CHECK(ids.size() == 1);
        if (!ids.empty()) CHECK(s.effectiveTags(ids[0]).empty());
    }
    CHECK_THROWS(s.promote(A, {item}, A, true, false));  // same system

    // archive & active switching
    s.setActive(A);
    s.setArchived(A, true);
    CHECK(s.active() != A);
    CHECK_THROWS(s.setActive(A));
    s.setArchived(A, false);
    s.setActive(A);

    // persistence roundtrip
    const char* tmp = "taglens_test_roundtrip.json";
    s.save(tmp);
    Store s2 = Store::load(tmp);
    std::remove(tmp);
    CHECK(s2.query(A, "series:*").size() == s.query(A, "series:*").size());
    CHECK(contains(s2.query(A, "\"rei ayanami\""), item2));
    CHECK(s2.canonical(alias1) == canon1);
    CHECK(s2.active() == s.active());

    // delete cascades: edges vanish with the node
    s.deleteNode(samus);
    CHECK(!contains(s.query(A, "series:metroid"), item));
    CHECK(s.effectiveTags(item).empty());
    (void)s.materialize(col);  // stale patches must not crash

    if (failures == 0) {
        printf("ALL %s PASSED\n", "TESTS");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
