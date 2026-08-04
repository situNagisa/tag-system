#pragma once
// taglens core — flat entities + self-referential tagging edges.
//
// Model:
//   Node — item and tag are the same kind of row. "Being a tag" is a computed
//          role (some node points an is-edge at you), never a schema type.
//   Edge — child --is--> parent : implication. Multi-parent DAG; no cycles in
//          the alias-collapsed graph (checked on every insert).
//          child --as--> parent : alias ("displays as"). Out-degree <= 1 per
//          node, no alias cycles, and the merge it causes must not create an
//          implication cycle.
//   System — an independent tag namespace ("lens"). Nodes/edges/collections
//          are hard-scoped to one system; exactly one system is active.
//   Collection — saved query + manual include/exclude patch (patch wins).
//   Provenance — every edge records source: "human" | "rule:*" | "model:*".
//          Only human/rule count as asserted; queries can filter on that.
//   promote — the single explicit door for copying facts between systems.
//          Inferred (model:*) edges do not cross it unless explicitly allowed.
//
// Storage is in-memory with JSON snapshot persistence. The public API is the
// contract; swapping in SQLite later does not change any signature here.
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "json.hpp"

namespace taglens {

struct TagError : std::runtime_error {
    explicit TagError(const std::string& m) : std::runtime_error(m) {}
};

enum class Kind { Is, As };

inline const char* kindName(Kind k) { return k == Kind::Is ? "is" : "as"; }
inline Kind kindFromName(const std::string& s) {
    if (s == "is") return Kind::Is;
    if (s == "as") return Kind::As;
    throw TagError("未知的边类型: " + s);
}

struct System {
    std::string id, name;
    long long created = 0;
    bool archived = false;
};

struct Node {
    std::string id, system, label, ref;
    long long created = 0;
};

struct Edge {
    std::string system, child, parent;
    Kind kind = Kind::Is;
    std::string source = "human";  // "human" | "rule:<name>" | "model:<name>@<ver>"
    double confidence = 1.0;
    long long created = 0;
};

struct Collection {
    std::string id, system, name, query;
    std::map<std::string, int> patch;  // nodeId -> +1 include / -1 exclude
};

class Store {
public:
    // -- systems (lenses) --
    const System& createSystem(const std::string& name, bool activate = true);
    const System& forkSystem(const std::string& srcId, const std::string& name);
    void setArchived(const std::string& id, bool archived);
    void deleteSystem(const std::string& id);
    void setActive(const std::string& id);
    const std::string& active() const { return active_; }
    const System* system(const std::string& id) const;
    std::vector<System> systems() const;

    // -- nodes --
    const Node& addNode(const std::string& sys, const std::string& label,
                        const std::string& ref = "");
    void renameNode(const std::string& id, const std::string& label);
    void deleteNode(const std::string& id);
    const Node* node(const std::string& id) const;
    std::vector<Node> nodesOf(const std::string& sys) const;
    const Node* findByLabel(const std::string& sys, const std::string& label,
                            bool preferTagRole = true) const;

    // -- edges (throw TagError on cycle / alias out-degree / duplicates) --
    void addEdge(const std::string& child, const std::string& parent, Kind kind,
                 const std::string& source = "human", double confidence = 1.0);
    void removeEdge(const std::string& child, const std::string& parent, Kind kind);
    std::vector<Edge> edgesOf(const std::string& sys) const;

    // -- resolution pipeline --
    // canonical: follow as-chain to its end (identity after alias merge)
    std::string canonical(const std::string& id) const;
    // effectiveTags: everything reachable from canonical(id) over the
    // alias-collapsed is-graph — the implication closure. Canonical ids.
    std::set<std::string> effectiveTags(const std::string& id, bool assertedOnly = false,
                                        double minConfidence = 0) const;
    std::map<std::string, std::set<std::string>> effectiveAll(
        const std::string& sys, bool assertedOnly = false, double minConfidence = 0) const;

    // -- query --
    // Syntax: whitespace = AND, OR/|, -term = NOT, (..) groups, "quoted term",
    // * wildcard. Special terms: name:<glob> (own label), has:ref,
    // is:tag / is:item / is:tagged / is:untagged. Everything else matches the
    // labels (including alias spellings) of the node's effective tags.
    // Empty expr matches all nodes of the system.
    std::vector<std::string> query(const std::string& sys, const std::string& expr,
                                   bool assertedOnly = false, double minConfidence = 0) const;

    // -- collections --
    const Collection& createCollection(const std::string& sys, const std::string& name,
                                       const std::string& query);
    void setCollectionQuery(const std::string& id, const std::string& query);
    void patchCollection(const std::string& id, const std::string& nodeId, int action);
    void deleteCollection(const std::string& id);
    const Collection* collection(const std::string& id) const;
    std::vector<Collection> collectionsOf(const std::string& sys) const;
    std::vector<std::string> materialize(const std::string& id, bool assertedOnly = false,
                                         double minConfidence = 0) const;

    // -- promote --
    // Copies the given nodes from srcSys into dstSys (label-matched dedupe),
    // optionally expanding each with its alias chain + implication closure,
    // then copies the edges among the copied set. Returns copied node count.
    int promote(const std::string& srcSys, const std::vector<std::string>& nodeIds,
                const std::string& dstSys, bool includeClosure = true,
                bool includeInferred = false);

    static bool isAsserted(const std::string& source) {
        return source == "human" || source.rfind("rule:", 0) == 0;
    }

    // -- persistence --
    tj::Value toJson() const;
    static Store fromJson(const tj::Value& v);
    void save(const std::string& path) const;
    static Store load(const std::string& path);  // missing file -> fresh store

private:
    std::map<std::string, System> systems_;
    std::map<std::string, Node> nodes_;
    std::vector<Edge> edges_;
    std::map<std::string, Collection> collections_;
    std::string active_;

    std::string freshId() const;
    // alias-collapsed is-graph: canon(child) -> {canon(parent), ...}
    std::map<std::string, std::set<std::string>> projectedIs(const std::string& sys,
                                                             bool assertedOnly,
                                                             double minConfidence) const;
    std::set<std::string> reachFrom(const std::string& start,
                                    const std::map<std::string, std::set<std::string>>& adj) const;
    std::vector<std::string> findIsCycle(const std::string& sys) const;
    void ensureActiveValid();
    void sortByLabel(std::vector<std::string>& ids) const;
};

}  // namespace taglens
