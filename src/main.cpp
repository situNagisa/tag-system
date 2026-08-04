#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "core.hpp"
#include "http.hpp"
#include "json.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace taglens;

static std::string readFile(const std::string& p, bool& ok) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        ok = false;
        return "";
    }
    ok = true;
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool fileExists(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return (bool)f;
}

static std::string dirOf(const std::string& p) {
    size_t i = p.find_last_of("/\\");
    return i == std::string::npos ? std::string(".") : p.substr(0, i);
}

static std::string mimeOf(const std::string& p) {
    auto ends = [&](const char* s) {
        size_t n = strlen(s);
        return p.size() >= n && p.compare(p.size() - n, n, s) == 0;
    };
    if (ends(".html")) return "text/html; charset=utf-8";
    if (ends(".js")) return "text/javascript; charset=utf-8";
    if (ends(".css")) return "text/css; charset=utf-8";
    if (ends(".json")) return "application/json; charset=utf-8";
    if (ends(".svg")) return "image/svg+xml";
    if (ends(".png")) return "image/png";
    if (ends(".ico")) return "image/x-icon";
    return "application/octet-stream";
}

static std::string trimCopy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

static tj::Value stateJson(Store& store) {
    tj::Value out = tj::Value::obj();
    tj::Value sys = tj::Value::arr();
    for (const System& s : store.systems()) {
        tj::Value v = tj::Value::obj();
        v.set("id", s.id).set("name", s.name).set("archived", s.archived)
            .set("active", s.id == store.active());
        sys.push(v);
    }
    out.set("systems", sys);
    out.set("active", store.active());

    const std::string act = store.active();
    auto eff = store.effectiveAll(act);
    tj::Value nodes = tj::Value::arr();
    for (const Node& n : store.nodesOf(act)) {
        tj::Value v = tj::Value::obj();
        v.set("id", n.id).set("label", n.label).set("ref", n.ref)
            .set("canonical", store.canonical(n.id));
        tj::Value ef = tj::Value::arr();
        for (const auto& t : eff[n.id]) ef.push(t);
        v.set("effective", ef);
        nodes.push(v);
    }
    out.set("nodes", nodes);

    tj::Value edges = tj::Value::arr();
    for (const Edge& e : store.edgesOf(act)) {
        tj::Value v = tj::Value::obj();
        v.set("child", e.child).set("parent", e.parent)
            .set("kind", std::string(kindName(e.kind))).set("source", e.source)
            .set("confidence", e.confidence);
        edges.push(v);
    }
    out.set("edges", edges);

    tj::Value cols = tj::Value::arr();
    for (const Collection& c : store.collectionsOf(act)) {
        tj::Value v = tj::Value::obj();
        v.set("id", c.id).set("name", c.name).set("query", c.query);
        tj::Value p = tj::Value::obj();
        for (const auto& kv : c.patch) p.set(kv.first, kv.second);
        v.set("patch", p);
        cols.push(v);
    }
    out.set("collections", cols);
    return out;
}

static tj::Value dispatch(Store& store, const tj::Value& rq, bool& mutated) {
    std::string op = rq.str("op");
    tj::Value res = tj::Value::obj();
    res.set("ok", true);
    mutated = true;

    if (op == "system.create") {
        res.set("id", store.createSystem(rq.str("name"), rq.boolean("activate", true)).id);
    } else if (op == "system.fork") {
        res.set("id", store.forkSystem(rq.str("id"), rq.str("name")).id);
    } else if (op == "system.archive") {
        store.setArchived(rq.str("id"), rq.boolean("archived", true));
    } else if (op == "system.delete") {
        store.deleteSystem(rq.str("id"));
    } else if (op == "system.activate") {
        store.setActive(rq.str("id"));
    } else if (op == "node.add") {
        res.set("id", store.addNode(store.active(), rq.str("label"), rq.str("ref")).id);
    } else if (op == "node.rename") {
        store.renameNode(rq.str("id"), rq.str("label"));
    } else if (op == "node.delete") {
        store.deleteNode(rq.str("id"));
    } else if (op == "edge.add") {
        store.addEdge(rq.str("child"), rq.str("parent"), kindFromName(rq.str("kind", "is")),
                      rq.str("source", "human"), rq.num("confidence", 1));
    } else if (op == "edge.del") {
        store.removeEdge(rq.str("child"), rq.str("parent"), kindFromName(rq.str("kind", "is")));
    } else if (op == "tag.apply") {
        const Node* item = store.node(rq.str("item"));
        if (!item) throw TagError("节点不存在");
        std::string label = trimCopy(rq.str("label"));
        const Node* t = store.findByLabel(store.active(), label, true);
        std::string tid = t ? t->id : store.addNode(store.active(), label).id;
        store.addEdge(item->id, tid, kindFromName(rq.str("kind", "is")),
                      rq.str("source", "human"), rq.num("confidence", 1));
        res.set("id", tid);
    } else if (op == "query") {
        mutated = false;
        auto ids = store.query(store.active(), rq.str("expr"), rq.boolean("assertedOnly"),
                               rq.num("minConfidence", 0));
        tj::Value arr = tj::Value::arr();
        for (const auto& id : ids) arr.push(id);
        res.set("ids", arr);
    } else if (op == "col.create") {
        res.set("id", store.createCollection(store.active(), rq.str("name"), rq.str("query")).id);
    } else if (op == "col.setquery") {
        store.setCollectionQuery(rq.str("id"), rq.str("query"));
    } else if (op == "col.patch") {
        store.patchCollection(rq.str("id"), rq.str("node"), (int)rq.num("action", 0));
    } else if (op == "col.delete") {
        store.deleteCollection(rq.str("id"));
    } else if (op == "col.materialize") {
        mutated = false;
        auto ids = store.materialize(rq.str("id"), rq.boolean("assertedOnly"),
                                     rq.num("minConfidence", 0));
        tj::Value arr = tj::Value::arr();
        for (const auto& id : ids) arr.push(id);
        res.set("ids", arr);
    } else if (op == "promote") {
        std::vector<std::string> ids;
        for (const auto& v : rq.get("nodeIds").items())
            if (v.isStr()) ids.push_back(v.s);
        int n = store.promote(rq.str("src", store.active()), ids, rq.str("dst"),
                              rq.boolean("includeClosure", true),
                              rq.boolean("includeInferred", false));
        res.set("copied", n);
    } else {
        throw TagError("未知操作: " + op);
    }
    return res;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    // UTF-8 strings (error messages carry Chinese) render garbled in a GBK console otherwise
    SetConsoleOutputCP(65001);
#endif
    int port = 8787;
    std::string db = "taglens_data.json";
    std::string web;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--port") port = atoi(next().c_str());
        else if (a == "--db") db = next();
        else if (a == "--web") web = next();
    }

    std::string exeDir = dirOf(argv[0]);
    std::vector<std::string> cands;
    if (!web.empty()) cands.push_back(web);
    cands.push_back("web");
    cands.push_back(exeDir + "/web");
    cands.push_back(exeDir + "/../web");
    std::string webRoot;
    for (const auto& c : cands)
        if (fileExists(c + "/index.html")) {
            webRoot = c;
            break;
        }

    Store store;
    try {
        store = Store::load(db);
    } catch (const std::exception& e) {
        fprintf(stderr, "FATAL: db file '%s' exists but cannot be parsed (%s).\n", db.c_str(),
                e.what());
        fprintf(stderr, "Refusing to start (would overwrite it on first change).\n");
        return 1;
    }
    try {
        store.save(db);
    } catch (const std::exception& e) {
        fprintf(stderr, "FATAL: cannot write db '%s' (%s)\n", db.c_str(), e.what());
        return 1;
    }

    std::mutex mu;
    Handler h = [&](const Request& rq) -> Response {
        std::lock_guard<std::mutex> lk(mu);
        Response rs;
        if (rq.path == "/api/state") {
            if (rq.method != "GET") {
                rs.status = 405;
                rs.body = "{\"ok\":false,\"error\":\"GET only\"}";
                return rs;
            }
            rs.body = stateJson(store).dump();
            return rs;
        }
        if (rq.path == "/api/op") {
            if (rq.method != "POST") {
                rs.status = 405;
                rs.body = "{\"ok\":false,\"error\":\"POST only\"}";
                return rs;
            }
            bool mutated = false;
            try {
                tj::Value in = tj::Value::parse(rq.body);
                tj::Value out = dispatch(store, in, mutated);
                if (mutated) store.save(db);
                rs.body = out.dump();
            } catch (const std::exception& e) {
                tj::Value out = tj::Value::obj();
                out.set("ok", false).set("error", std::string(e.what()));
                rs.body = out.dump();
            }
            return rs;
        }
        if (rq.method != "GET") {
            rs.status = 405;
            rs.contentType = "text/plain";
            rs.body = "method not allowed";
            return rs;
        }
        std::string rel = rq.path == "/" ? "/index.html" : rq.path;
        if (rel.find("..") != std::string::npos || webRoot.empty()) {
            rs.status = 404;
            rs.contentType = "text/html; charset=utf-8";
            rs.body = webRoot.empty()
                          ? "<h1>web root not found</h1><p>start with --web &lt;dir&gt;</p>"
                          : "<h1>404</h1>";
            return rs;
        }
        bool ok = false;
        std::string data = readFile(webRoot + rel, ok);
        if (!ok) {
            rs.status = 404;
            rs.contentType = "text/html; charset=utf-8";
            rs.body = "<h1>404</h1>";
            return rs;
        }
        rs.contentType = mimeOf(rel);
        rs.body = data;
        return rs;
    };

    auto banner = [&]() {
        printf("taglens is running.\n");
        printf("  OPEN THIS IN YOUR BROWSER:  http://127.0.0.1:%d\n", port);
        printf("  db  = %s\n  web = %s\n", db.c_str(),
               webRoot.empty() ? "<none>" : webRoot.c_str());
        printf("  (keep this window open; press Ctrl+C to stop)\n");
        fflush(stdout);
    };
    if (!serve(port, h, banner)) {
        fprintf(stderr,
                "ERROR: cannot listen on 127.0.0.1:%d.\n"
                "Most likely taglens is ALREADY RUNNING - just open http://127.0.0.1:%d in a "
                "browser.\nOtherwise another program holds this port; retry with --port 8790.\n",
                port, port);
        return 1;
    }
    return 0;
}
