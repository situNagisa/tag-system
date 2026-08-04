#include "core.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>

namespace taglens {

// ---------------------------------------------------------------- utilities

static long long nowSec() {
    return (long long)std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

static std::string trimCopy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

std::string Store::freshId() const {
    static std::mt19937_64 rng([] {
        std::random_device rd;
        uint64_t seed = (uint64_t(rd()) << 32) ^ rd();
        seed ^= (uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count();
        return seed;
    }());
    const char* hex = "0123456789abcdef";
    for (;;) {
        uint64_t v = rng();
        std::string id(12, '0');
        for (int i = 0; i < 12; i++) {
            id[size_t(i)] = hex[v & 15];
            v >>= 4;
        }
        if (!nodes_.count(id) && !systems_.count(id) && !collections_.count(id)) return id;
    }
}

// ---------------------------------------------------------------- systems

const System& Store::createSystem(const std::string& name, bool activate) {
    System s;
    s.id = freshId();
    s.name = trimCopy(name).empty() ? "未命名系统" : trimCopy(name);
    s.created = nowSec();
    System& ref = systems_[s.id] = s;
    if (activate || active_.empty()) active_ = ref.id;
    return ref;
}

const System* Store::system(const std::string& id) const {
    auto it = systems_.find(id);
    return it == systems_.end() ? nullptr : &it->second;
}

std::vector<System> Store::systems() const {
    std::vector<System> out;
    for (const auto& kv : systems_) out.push_back(kv.second);
    std::sort(out.begin(), out.end(),
              [](const System& a, const System& b) { return a.created < b.created; });
    return out;
}

void Store::setActive(const std::string& id) {
    const System* s = system(id);
    if (!s) throw TagError("系统不存在");
    if (s->archived) throw TagError("系统已归档，请先恢复");
    active_ = id;
}

void Store::ensureActiveValid() {
    const System* act = system(active_);
    if (act && !act->archived) return;
    active_.clear();
    for (const auto& kv : systems_)
        if (!kv.second.archived) {
            active_ = kv.first;
            return;
        }
    createSystem("默认系统", true);
}

void Store::setArchived(const std::string& id, bool archived) {
    auto it = systems_.find(id);
    if (it == systems_.end()) throw TagError("系统不存在");
    it->second.archived = archived;
    ensureActiveValid();
}

void Store::deleteSystem(const std::string& id) {
    if (!system(id)) throw TagError("系统不存在");
    for (auto it = nodes_.begin(); it != nodes_.end();)
        it = it->second.system == id ? nodes_.erase(it) : std::next(it);
    edges_.erase(std::remove_if(edges_.begin(), edges_.end(),
                                [&](const Edge& e) { return e.system == id; }),
                 edges_.end());
    for (auto it = collections_.begin(); it != collections_.end();)
        it = it->second.system == id ? collections_.erase(it) : std::next(it);
    systems_.erase(id);
    ensureActiveValid();
}

const System& Store::forkSystem(const std::string& srcId, const std::string& name) {
    const System* src = system(srcId);
    if (!src) throw TagError("系统不存在");
    std::string newName = trimCopy(name).empty() ? src->name + " (fork)" : trimCopy(name);

    std::vector<Node> srcNodes;
    for (const auto& kv : nodes_)
        if (kv.second.system == srcId) srcNodes.push_back(kv.second);
    std::vector<Edge> srcEdges;
    for (const auto& e : edges_)
        if (e.system == srcId) srcEdges.push_back(e);
    std::vector<Collection> srcCols;
    for (const auto& kv : collections_)
        if (kv.second.system == srcId) srcCols.push_back(kv.second);

    std::string nsId = createSystem(newName, false).id;
    std::map<std::string, std::string> remap;
    for (const auto& n0 : srcNodes) {
        Node n = n0;
        n.id = freshId();
        n.system = nsId;
        remap[n0.id] = n.id;
        nodes_[n.id] = n;
    }
    for (const auto& e0 : srcEdges) {
        Edge e = e0;
        e.system = nsId;
        e.child = remap[e0.child];
        e.parent = remap[e0.parent];
        edges_.push_back(e);
    }
    for (const auto& c0 : srcCols) {
        Collection c;
        c.id = freshId();
        c.system = nsId;
        c.name = c0.name;
        c.query = c0.query;
        for (const auto& kv : c0.patch) {
            auto it = remap.find(kv.first);
            if (it != remap.end()) c.patch[it->second] = kv.second;
        }
        collections_[c.id] = c;
    }
    return *system(nsId);
}

// ---------------------------------------------------------------- nodes

const Node& Store::addNode(const std::string& sys, const std::string& label,
                           const std::string& ref) {
    if (!system(sys)) throw TagError("系统不存在");
    std::string l = trimCopy(label);
    if (l.empty()) throw TagError("名称不能为空");
    Node n;
    n.id = freshId();
    n.system = sys;
    n.label = l;
    n.ref = trimCopy(ref);
    n.created = nowSec();
    Node& r = nodes_[n.id] = n;
    return r;
}

void Store::renameNode(const std::string& id, const std::string& label) {
    auto it = nodes_.find(id);
    if (it == nodes_.end()) throw TagError("节点不存在");
    std::string l = trimCopy(label);
    if (l.empty()) throw TagError("名称不能为空");
    it->second.label = l;
}

void Store::deleteNode(const std::string& id) {
    if (!nodes_.count(id)) throw TagError("节点不存在");
    nodes_.erase(id);
    edges_.erase(std::remove_if(edges_.begin(), edges_.end(),
                                [&](const Edge& e) { return e.child == id || e.parent == id; }),
                 edges_.end());
    for (auto& kv : collections_) kv.second.patch.erase(id);
}

const Node* Store::node(const std::string& id) const {
    auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
}

std::vector<Node> Store::nodesOf(const std::string& sys) const {
    std::vector<Node> out;
    for (const auto& kv : nodes_)
        if (kv.second.system == sys) out.push_back(kv.second);
    std::sort(out.begin(), out.end(),
              [](const Node& a, const Node& b) { return a.label < b.label; });
    return out;
}

const Node* Store::findByLabel(const std::string& sys, const std::string& label,
                               bool preferTagRole) const {
    std::string l = trimCopy(label);
    const Node* first = nullptr;
    for (const auto& kv : nodes_) {
        if (kv.second.system != sys || kv.second.label != l) continue;
        if (!first) first = &kv.second;
        if (!preferTagRole) return &kv.second;
        for (const auto& e : edges_)
            if (e.kind == Kind::Is && e.parent == kv.first) return &kv.second;
    }
    return first;
}

// ---------------------------------------------------------------- edges

std::vector<Edge> Store::edgesOf(const std::string& sys) const {
    std::vector<Edge> out;
    for (const auto& e : edges_)
        if (e.system == sys) out.push_back(e);
    return out;
}

std::string Store::canonical(const std::string& id) const {
    std::string cur = id;
    std::set<std::string> seen;
    for (;;) {
        if (!seen.insert(cur).second) return cur;  // defensive; invariant forbids this
        const Edge* nxt = nullptr;
        for (const auto& e : edges_)
            if (e.kind == Kind::As && e.child == cur) {
                nxt = &e;
                break;
            }
        if (!nxt) return cur;
        cur = nxt->parent;
    }
}

std::map<std::string, std::set<std::string>> Store::projectedIs(const std::string& sys,
                                                                bool assertedOnly,
                                                                double minConfidence) const {
    std::map<std::string, std::set<std::string>> adj;
    for (const auto& e : edges_) {
        if (e.system != sys || e.kind != Kind::Is) continue;
        if (assertedOnly && !isAsserted(e.source)) continue;
        if (e.confidence < minConfidence) continue;
        std::string c = canonical(e.child), p = canonical(e.parent);
        if (c != p) adj[c].insert(p);
    }
    return adj;
}

std::set<std::string> Store::reachFrom(
    const std::string& start, const std::map<std::string, std::set<std::string>>& adj) const {
    std::set<std::string> out;
    std::vector<std::string> stack{start};
    std::set<std::string> vis{start};
    while (!stack.empty()) {
        std::string cur = stack.back();
        stack.pop_back();
        auto it = adj.find(cur);
        if (it == adj.end()) continue;
        for (const auto& p : it->second)
            if (vis.insert(p).second) {
                out.insert(p);
                stack.push_back(p);
            }
    }
    return out;
}

std::vector<std::string> Store::findIsCycle(const std::string& sys) const {
    auto adj = projectedIs(sys, false, 0);
    std::map<std::string, int> state;  // 0 new, 1 on stack, 2 done
    std::vector<std::string> path, cyc;
    std::function<bool(const std::string&)> dfs = [&](const std::string& u) -> bool {
        state[u] = 1;
        path.push_back(u);
        auto it = adj.find(u);
        if (it != adj.end()) {
            for (const auto& v : it->second) {
                auto st = state.find(v);
                int sv = st == state.end() ? 0 : st->second;
                if (sv == 1) {
                    auto pos = std::find(path.begin(), path.end(), v);
                    cyc.assign(pos, path.end());
                    cyc.push_back(v);
                    return true;
                }
                if (sv == 0 && dfs(v)) return true;
            }
        }
        path.pop_back();
        state[u] = 2;
        return false;
    };
    for (const auto& kv : adj) {
        auto st = state.find(kv.first);
        if ((st == state.end() || st->second == 0) && dfs(kv.first)) return cyc;
    }
    return {};
}

void Store::addEdge(const std::string& child, const std::string& parent, Kind kind,
                    const std::string& source, double confidence) {
    const Node* c = node(child);
    const Node* p = node(parent);
    if (!c || !p) throw TagError("节点不存在");
    if (c->system != p->system) throw TagError("不能跨系统连边");
    if (child == parent) throw TagError("不能连到自己");
    for (const auto& e : edges_)
        if (e.child == child && e.parent == parent && e.kind == kind)
            throw TagError("这条边已存在");
    if (confidence < 0) confidence = 0;
    if (confidence > 1) confidence = 1;

    if (kind == Kind::Is && canonical(child) == canonical(parent))
        throw TagError("'" + c->label + "' 与 '" + p->label + "' 是同一标签的别名，蕴含无意义");

    if (kind == Kind::As) {
        for (const auto& e : edges_)
            if (e.kind == Kind::As && e.child == child)
                throw TagError("'" + c->label + "' 已有别名指向；as 出度不能超过 1");
        // walking the alias chain from the new parent must never reach child
        std::string cur = parent;
        std::set<std::string> guard{child};
        for (;;) {
            if (!guard.insert(cur).second) throw TagError("别名关系会成环，已拒绝");
            const Edge* nxt = nullptr;
            for (const auto& e : edges_)
                if (e.kind == Kind::As && e.child == cur) {
                    nxt = &e;
                    break;
                }
            if (!nxt) break;
            cur = nxt->parent;
        }
    }

    Edge e;
    e.system = c->system;
    e.child = child;
    e.parent = parent;
    e.kind = kind;
    e.source = trimCopy(source).empty() ? "human" : trimCopy(source);
    e.confidence = confidence;
    e.created = nowSec();
    edges_.push_back(e);

    // full recheck on the alias-collapsed graph: an as-edge can merge two nodes
    // and thereby close an implication loop that neither relation shows alone
    std::vector<std::string> cyc = findIsCycle(c->system);
    if (!cyc.empty()) {
        edges_.pop_back();
        std::string pathStr;
        for (size_t i = 0; i < cyc.size(); i++) {
            const Node* n2 = node(cyc[i]);
            pathStr += n2 ? n2->label : cyc[i];
            if (i + 1 < cyc.size()) pathStr += " → ";
        }
        throw TagError(std::string(kind == Kind::Is ? "蕴含" : "别名") +
                       "会导致循环，已拒绝: " + pathStr);
    }
    if (kind == Kind::As) {
        // an alias merge must not degenerate any existing implication into a
        // self-loop (would be silently dropped by projection otherwise)
        for (const auto& e2 : edges_) {
            if (e2.system != c->system || e2.kind != Kind::Is) continue;
            if (canonical(e2.child) == canonical(e2.parent)) {
                edges_.pop_back();
                const Node* a2 = node(e2.child);
                const Node* b2 = node(e2.parent);
                throw TagError("该别名会让蕴含边 '" + (a2 ? a2->label : e2.child) + " → " +
                               (b2 ? b2->label : e2.parent) + "' 退化为自环，已拒绝");
            }
        }
    }
}

void Store::removeEdge(const std::string& child, const std::string& parent, Kind kind) {
    auto it = std::find_if(edges_.begin(), edges_.end(), [&](const Edge& e) {
        return e.child == child && e.parent == parent && e.kind == kind;
    });
    if (it == edges_.end()) throw TagError("边不存在");
    edges_.erase(it);
}

// ---------------------------------------------------------------- resolution

std::set<std::string> Store::effectiveTags(const std::string& id, bool assertedOnly,
                                           double minConfidence) const {
    const Node* nd = node(id);
    if (!nd) throw TagError("节点不存在");
    auto adj = projectedIs(nd->system, assertedOnly, minConfidence);
    return reachFrom(canonical(id), adj);
}

std::map<std::string, std::set<std::string>> Store::effectiveAll(const std::string& sys,
                                                                 bool assertedOnly,
                                                                 double minConfidence) const {
    auto adj = projectedIs(sys, assertedOnly, minConfidence);
    std::map<std::string, std::set<std::string>> out;
    for (const auto& kv : nodes_)
        if (kv.second.system == sys) out[kv.first] = reachFrom(canonical(kv.first), adj);
    return out;
}

// ---------------------------------------------------------------- query

namespace {

struct Tok {
    enum K { LP, RP, NOT, OR, TERM } k;
    std::string text;
};

std::vector<Tok> lex(const std::string& s) {
    std::vector<Tok> out;
    size_t i = 0, n = s.size();
    while (i < n) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            i++;
            continue;
        }
        if (c == '(') { out.push_back({Tok::LP, "("}); i++; continue; }
        if (c == ')') { out.push_back({Tok::RP, ")"}); i++; continue; }
        if (c == '|') { out.push_back({Tok::OR, "|"}); i++; continue; }
        if (c == '-' || c == '!') { out.push_back({Tok::NOT, "-"}); i++; continue; }
        if (c == '"') {
            i++;
            std::string w;
            while (i < n && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < n) { w += s[i + 1]; i += 2; }
                else w += s[i++];
            }
            if (i >= n) throw TagError("查询语法错误：引号未闭合");
            i++;
            out.push_back({Tok::TERM, w});
            continue;
        }
        size_t j = i;
        while (j < n) {
            char d = s[j];
            if (d == ' ' || d == '\t' || d == '\n' || d == '\r' || d == '(' || d == ')' ||
                d == '"' || d == '|')
                break;
            j++;
        }
        std::string w = s.substr(i, j - i);
        i = j;
        if (w == "OR" || w == "or" || w == "Or") out.push_back({Tok::OR, w});
        else out.push_back({Tok::TERM, w});
    }
    return out;
}

struct QNode {
    enum K { And, Or, Not, Term, All } k = All;
    std::vector<QNode> kids;
    std::string term;
};

struct QParser {
    const std::vector<Tok>& t;
    size_t i = 0;
    explicit QParser(const std::vector<Tok>& toks) : t(toks) {}
    bool at(Tok::K k) const { return i < t.size() && t[i].k == k; }
    QNode expr() {
        QNode n;
        n.k = QNode::Or;
        n.kids.push_back(andGroup());
        while (at(Tok::OR)) {
            i++;
            n.kids.push_back(andGroup());
        }
        return n.kids.size() == 1 ? n.kids[0] : n;
    }
    QNode andGroup() {
        QNode n;
        n.k = QNode::And;
        while (i < t.size() && !at(Tok::RP) && !at(Tok::OR)) n.kids.push_back(unary());
        if (n.kids.empty()) throw TagError("查询语法错误：空的子表达式");
        return n.kids.size() == 1 ? n.kids[0] : n;
    }
    QNode unary() {
        if (at(Tok::NOT)) {
            i++;
            QNode n;
            n.k = QNode::Not;
            n.kids.push_back(unary());
            return n;
        }
        if (at(Tok::LP)) {
            i++;
            QNode n = expr();
            if (!at(Tok::RP)) throw TagError("查询语法错误：缺少 ')'");
            i++;
            return n;
        }
        if (at(Tok::TERM)) {
            QNode n;
            n.k = QNode::Term;
            n.term = t[i++].text;
            return n;
        }
        throw TagError("查询语法错误：意外的符号");
    }
};

std::string lowerAscii(std::string v) {
    for (char& c : v)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return v;
}

bool globMatch(const std::string& pat0, const std::string& txt0) {
    std::string pat = lowerAscii(pat0), txt = lowerAscii(txt0);
    size_t p = 0, t = 0, star = std::string::npos, mark = 0;
    while (t < txt.size()) {
        if (p < pat.size() && pat[p] == txt[t]) {
            p++;
            t++;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') p++;
    return p == pat.size();
}

struct EvalCtx {
    const Node* nd;
    const std::set<std::string>* effLabels;
    bool tagRole;
    bool tagged;
};

bool evalTerm(const std::string& term, const EvalCtx& c) {
    if (term.rfind("name:", 0) == 0) return globMatch(term.substr(5), c.nd->label);
    if (term == "has:ref") return !c.nd->ref.empty();
    if (term == "is:tag") return c.tagRole;
    if (term == "is:item") return !c.tagRole;
    if (term == "is:tagged") return c.tagged;
    if (term == "is:untagged") return !c.tagged;
    for (const auto& l : *c.effLabels)
        if (globMatch(term, l)) return true;
    return false;
}

bool evalQ(const QNode& q, const EvalCtx& c) {
    switch (q.k) {
        case QNode::All: return true;
        case QNode::Term: return evalTerm(q.term, c);
        case QNode::Not: return !evalQ(q.kids[0], c);
        case QNode::And:
            for (const auto& k : q.kids)
                if (!evalQ(k, c)) return false;
            return true;
        case QNode::Or:
            for (const auto& k : q.kids)
                if (evalQ(k, c)) return true;
            return false;
    }
    return false;
}

}  // namespace

void Store::sortByLabel(std::vector<std::string>& ids) const {
    std::sort(ids.begin(), ids.end(), [&](const std::string& a, const std::string& b) {
        const Node* na = node(a);
        const Node* nb = node(b);
        const std::string& la = na ? na->label : a;
        const std::string& lb = nb ? nb->label : b;
        if (la != lb) return la < lb;
        return a < b;
    });
}

std::vector<std::string> Store::query(const std::string& sys, const std::string& expr,
                                      bool assertedOnly, double minConfidence) const {
    if (!system(sys)) throw TagError("系统不存在");
    QNode ast;
    {
        std::vector<Tok> toks = lex(expr);
        if (!toks.empty()) {
            QParser qp(toks);
            ast = qp.expr();
            if (qp.i != toks.size()) throw TagError("查询语法错误：多余的 ')'");
        }
    }
    auto adj = projectedIs(sys, assertedOnly, minConfidence);
    // canonical id -> every label that collapses onto it (so both alias
    // spellings are searchable, Hydrus-sibling style)
    std::map<std::string, std::set<std::string>> labelsOf;
    for (const auto& kv : nodes_)
        if (kv.second.system == sys) labelsOf[canonical(kv.first)].insert(kv.second.label);
    std::set<std::string> tagRole;
    for (const auto& e : edges_)
        if (e.system == sys && e.kind == Kind::Is) tagRole.insert(e.parent);

    std::vector<std::string> out;
    for (const auto& kv : nodes_) {
        const Node& nd = kv.second;
        if (nd.system != sys) continue;
        std::set<std::string> eff = reachFrom(canonical(nd.id), adj);
        std::set<std::string> effLabels;
        for (const auto& t : eff) {
            auto it = labelsOf.find(t);
            if (it != labelsOf.end()) effLabels.insert(it->second.begin(), it->second.end());
        }
        EvalCtx c{&nd, &effLabels, tagRole.count(nd.id) > 0, !eff.empty()};
        if (evalQ(ast, c)) out.push_back(nd.id);
    }
    sortByLabel(out);
    return out;
}

// ---------------------------------------------------------------- collections

const Collection& Store::createCollection(const std::string& sys, const std::string& name,
                                          const std::string& query) {
    if (!system(sys)) throw TagError("系统不存在");
    Collection c;
    c.id = freshId();
    c.system = sys;
    c.name = trimCopy(name).empty() ? (trimCopy(query).empty() ? "collection" : trimCopy(query))
                                    : trimCopy(name);
    c.query = query;
    Collection& r = collections_[c.id] = c;
    return r;
}

const Collection* Store::collection(const std::string& id) const {
    auto it = collections_.find(id);
    return it == collections_.end() ? nullptr : &it->second;
}

void Store::setCollectionQuery(const std::string& id, const std::string& query) {
    auto it = collections_.find(id);
    if (it == collections_.end()) throw TagError("collection 不存在");
    it->second.query = query;
}

void Store::patchCollection(const std::string& id, const std::string& nodeId, int action) {
    auto it = collections_.find(id);
    if (it == collections_.end()) throw TagError("collection 不存在");
    if (action == 0) {
        it->second.patch.erase(nodeId);
        return;
    }
    const Node* n = node(nodeId);
    if (!n || n->system != it->second.system) throw TagError("节点不在该 collection 的系统中");
    it->second.patch[nodeId] = action > 0 ? 1 : -1;
}

void Store::deleteCollection(const std::string& id) {
    if (!collections_.erase(id)) throw TagError("collection 不存在");
}

std::vector<Collection> Store::collectionsOf(const std::string& sys) const {
    std::vector<Collection> out;
    for (const auto& kv : collections_)
        if (kv.second.system == sys) out.push_back(kv.second);
    std::sort(out.begin(), out.end(),
              [](const Collection& a, const Collection& b) { return a.name < b.name; });
    return out;
}

std::vector<std::string> Store::materialize(const std::string& id, bool assertedOnly,
                                            double minConfidence) const {
    const Collection* c = collection(id);
    if (!c) throw TagError("collection 不存在");
    std::set<std::string> result;
    if (!trimCopy(c->query).empty())
        for (const auto& nid : query(c->system, c->query, assertedOnly, minConfidence))
            result.insert(nid);
    for (const auto& kv : c->patch) {
        if (!nodes_.count(kv.first)) continue;
        if (kv.second > 0) result.insert(kv.first);
        else result.erase(kv.first);
    }
    std::vector<std::string> out(result.begin(), result.end());
    sortByLabel(out);
    return out;
}

// ---------------------------------------------------------------- promote

int Store::promote(const std::string& srcSys, const std::vector<std::string>& nodeIds,
                   const std::string& dstSys, bool includeClosure, bool includeInferred) {
    if (!system(srcSys)) throw TagError("来源系统不存在");
    const System* dst = system(dstSys);
    if (!dst) throw TagError("目标系统不存在");
    if (srcSys == dstSys) throw TagError("来源与目标是同一个系统");
    if (dst->archived) throw TagError("目标系统已归档");

    std::set<std::string> sel;
    for (const auto& id : nodeIds) {
        const Node* n = node(id);
        if (!n || n->system != srcSys) throw TagError("节点不在来源系统中: " + id);
        sel.insert(id);
    }
    if (sel.empty()) throw TagError("没有选中任何节点");

    if (includeClosure) {
        auto adj = projectedIs(srcSys, !includeInferred, 0);
        std::vector<std::string> seed(sel.begin(), sel.end());
        for (const auto& id : seed) {
            std::string cur = id;
            std::set<std::string> guard;
            while (guard.insert(cur).second) {
                sel.insert(cur);
                const Edge* nxt = nullptr;
                for (const auto& e : edges_)
                    if (e.kind == Kind::As && e.child == cur) {
                        nxt = &e;
                        break;
                    }
                if (!nxt) break;
                cur = nxt->parent;
            }
            for (const auto& t : reachFrom(canonical(id), adj)) sel.insert(t);
        }
    }

    std::map<std::string, std::string> remap;
    for (const auto& id : sel) {
        const Node* n = node(id);
        const Node* ex = findByLabel(dstSys, n->label, true);
        remap[id] = ex ? ex->id : addNode(dstSys, n->label, n->ref).id;
    }

    std::vector<Edge> toCopy;
    for (const auto& e : edges_) {
        if (e.system != srcSys || !sel.count(e.child) || !sel.count(e.parent)) continue;
        if (!includeInferred && !isAsserted(e.source)) continue;
        toCopy.push_back(e);
    }
    for (const auto& e : toCopy) {
        try {
            addEdge(remap[e.child], remap[e.parent], e.kind, e.source, e.confidence);
        } catch (const TagError&) {
            // duplicate in destination, or an invariant would break there — skip
        }
    }
    return (int)remap.size();
}

// ---------------------------------------------------------------- persistence

tj::Value Store::toJson() const {
    tj::Value root = tj::Value::obj();
    root.set("version", 1);
    root.set("active", active_);
    tj::Value sys = tj::Value::arr();
    for (const auto& kv : systems_) {
        const System& s = kv.second;
        tj::Value v = tj::Value::obj();
        v.set("id", s.id).set("name", s.name).set("created", s.created).set("archived", s.archived);
        sys.push(v);
    }
    root.set("systems", sys);
    tj::Value nodes = tj::Value::arr();
    for (const auto& kv : nodes_) {
        const Node& n = kv.second;
        tj::Value v = tj::Value::obj();
        v.set("id", n.id).set("system", n.system).set("label", n.label).set("ref", n.ref)
            .set("created", n.created);
        nodes.push(v);
    }
    root.set("nodes", nodes);
    tj::Value edges = tj::Value::arr();
    for (const Edge& e : edges_) {
        tj::Value v = tj::Value::obj();
        v.set("system", e.system).set("child", e.child).set("parent", e.parent)
            .set("kind", std::string(kindName(e.kind))).set("source", e.source)
            .set("confidence", e.confidence).set("created", e.created);
        edges.push(v);
    }
    root.set("edges", edges);
    tj::Value cols = tj::Value::arr();
    for (const auto& kv : collections_) {
        const Collection& c = kv.second;
        tj::Value v = tj::Value::obj();
        v.set("id", c.id).set("system", c.system).set("name", c.name).set("query", c.query);
        tj::Value p = tj::Value::obj();
        for (const auto& pk : c.patch) p.set(pk.first, pk.second);
        v.set("patch", p);
        cols.push(v);
    }
    root.set("collections", cols);
    return root;
}

Store Store::fromJson(const tj::Value& v) {
    Store s;
    for (const auto& e : v.get("systems").items()) {
        System sys;
        sys.id = e.str("id");
        sys.name = e.str("name");
        sys.created = (long long)e.num("created");
        sys.archived = e.boolean("archived");
        if (!sys.id.empty()) s.systems_[sys.id] = sys;
    }
    for (const auto& e : v.get("nodes").items()) {
        Node n;
        n.id = e.str("id");
        n.system = e.str("system");
        n.label = e.str("label");
        n.ref = e.str("ref");
        n.created = (long long)e.num("created");
        if (!n.id.empty() && s.systems_.count(n.system)) s.nodes_[n.id] = n;
    }
    for (const auto& e : v.get("edges").items()) {
        Edge ed;
        ed.system = e.str("system");
        ed.child = e.str("child");
        ed.parent = e.str("parent");
        ed.kind = e.str("kind") == "as" ? Kind::As : Kind::Is;
        ed.source = e.str("source", "human");
        ed.confidence = e.num("confidence", 1);
        ed.created = (long long)e.num("created");
        if (s.nodes_.count(ed.child) && s.nodes_.count(ed.parent)) s.edges_.push_back(ed);
    }
    for (const auto& e : v.get("collections").items()) {
        Collection c;
        c.id = e.str("id");
        c.system = e.str("system");
        c.name = e.str("name");
        c.query = e.str("query");
        for (const auto& kv : e.get("patch").fields())
            if (kv.second.isNum()) c.patch[kv.first] = kv.second.n > 0 ? 1 : -1;
        if (!c.id.empty() && s.systems_.count(c.system)) s.collections_[c.id] = c;
    }
    s.active_ = v.str("active");
    if (s.systems_.empty()) {
        s.createSystem("默认系统", true);
    } else {
        const System* act = s.system(s.active_);
        if (!act) {
            s.active_.clear();
            for (const auto& kv : s.systems_)
                if (!kv.second.archived) {
                    s.active_ = kv.first;
                    break;
                }
            if (s.active_.empty()) s.active_ = s.systems_.begin()->first;
        }
    }
    return s;
}

void Store::save(const std::string& path) const {
    std::string data = toJson().dump();
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) throw TagError("无法写入: " + tmp);
        f.write(data.data(), (std::streamsize)data.size());
        if (!f.good()) throw TagError("写入失败: " + tmp);
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) throw TagError("无法替换数据文件: " + path);
}

Store Store::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        Store s;
        s.createSystem("默认系统", true);
        return s;
    }
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return fromJson(tj::Value::parse(data));
}

}  // namespace taglens
