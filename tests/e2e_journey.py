# -*- coding: utf-8 -*-
"""端到端用户旅程：像真实 UI 一样打真实 server（默认 127.0.0.1:8787）。

覆盖：资产加载 → 同步（真实 lark-cli）→ 设置保存 → 手动任务(中文) →
+视图(种子系统) → 打标签/建 DAG/环拒绝 → 查询 → 集合+补丁 → promote →
done/hide/删除 → fork/归档/删除系统+关联清理 → 同步期间并发 state。

用法: python tests/e2e_journey.py [port]
"""
import json
import sys
import threading
import time
import urllib.request

BASE = f"http://127.0.0.1:{sys.argv[1] if len(sys.argv) > 1 else 8787}"
passed, failed = 0, 0


def check(cond, what):
    global passed, failed
    if cond:
        passed += 1
        print(f"  ok  {what}")
    else:
        failed += 1
        print(f"FAIL  {what}")


def get(path):
    with urllib.request.urlopen(BASE + path, timeout=120) as r:
        return r.status, r.read()


def op(op_name, **params):
    body = json.dumps({"op": op_name, **params}, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        BASE + "/api/op", data=body, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=180) as r:
        return json.loads(r.read().decode("utf-8"))


def state():
    return json.loads(get("/api/state")[1].decode("utf-8"))


print("== 1. 页面资产 ==")
st, page = get("/")
check(st == 200 and "任务与标签".encode() in page, "index.html 200 且标题正确")
check(get("/app.js")[0] == 200, "app.js 200")
check(get("/style.css")[0] == 200, "style.css 200")

print("== 2. 同步（真实 lark-cli, --as user）==")
r = op("tasks.sync")
check(r.get("ok") is True, "tasks.sync ok")
srcs = {s["source"]: s for s in r.get("sources", [])}
check(srcs.get("lark-task", {}).get("ok") is True,
      f"lark-task ok（err={srcs.get('lark-task', {}).get('error', '')[:60]}）")
check(srcs.get("lark-approval", {}).get("ok") is True,
      f"lark-approval ok（err={srcs.get('lark-approval', {}).get('error', '')[:60]}）")
d = state()
lark_tasks = [t for t in d["tasks"] if t["source"] == "lark-task"]
check(len(lark_tasks) >= 1, f"同步到 {len(lark_tasks)} 条飞书任务")
check(all(not t["stale"] for t in lark_tasks), "飞书任务均非失联")

print("== 3. 设置保存（saveCfg 同款载荷）==")
cfg = d["config"]
cfg["sync_minutes"] = 7
r = op("config.set", config=cfg)
check(r.get("ok") is True, "config.set ok")
check(state()["config"]["sync_minutes"] == 7, "sync_minutes 往返 7")
cfg["sync_minutes"] = 5
op("config.set", config=cfg)

print("== 4. 手动任务（中文）==")
r = op("task.add", title="联调 aipl 的 ibus 通路", url="https://example.com/x")
tid = r["id"]
check(r.get("ok") is True and tid.startswith("manual:"), "task.add 中文标题")
t = next(t for t in state()["tasks"] if t["id"] == tid)
check(t["title"] == "联调 aipl 的 ibus 通路", "中文标题字节级完好")

print("== 5. +视图：种子系统 ==")
r = op("task.newsystem", id=tid, name="联调视图")
sysid, seed = r["system"], r["seed"]
check(r.get("ok") is True, "task.newsystem ok")
d = state()
check(d["active"] == sysid, "新系统已激活")
check(any(n["id"] == seed and n["ref"] == "https://example.com/x" for n in d["nodes"]),
      "种子节点带 ref")
check(sysid in next(t for t in d["tasks"] if t["id"] == tid)["systems"], "任务关联了系统")

print("== 6. 打标签 / DAG / 环拒绝 ==")
r = op("tag.apply", item=seed, label="状态:进行中")
tag1 = r["id"]
check(r.get("ok") is True, "tag.apply 状态:进行中")
r = op("tag.apply", item=tag1, label="状态:*")  # 标签打标签
tag2 = r["id"]
check(r.get("ok") is True, "标签给标签打标签")
r = op("edge.add", child=tag2, parent=seed, kind="is")
check(r.get("ok") is False and "循环" in r.get("error", ""), f"成环被拒: {r.get('error','')[:40]}")
r = op("tag.apply", item=seed, label="proj:aipl", source="model:demo@1", confidence=0.6)
check(r.get("ok") is True, "AI 推断标签")

print("== 7. 查询 ==")
ids = op("query", expr="状态:*")["ids"]
check(seed in ids and tag1 in ids, "查询 状态:* 命中种子+标签")
ids = op("query", expr="proj:*", assertedOnly=True)["ids"]
check(seed not in ids, "assertedOnly 滤掉 AI 推断")

print("== 8. 集合 + 手工补丁 ==")
col = op("col.create", name="进行中的", query="状态:进行中")["id"]
ids = op("col.materialize", id=col)["ids"]
check(seed in ids, "materialize 命中")
op("col.patch", id=col, node=seed, action=-1)
check(seed not in op("col.materialize", id=col)["ids"], "手工排除优先于查询")

print("== 9. promote ==")
other = op("system.create", name="沉淀区", activate=False)["id"]
r = op("promote", nodeIds=[seed], dst=other, includeClosure=True)
check(r.get("ok") is True and r["copied"] >= 3, f"promote 带闭包复制 {r.get('copied')} 节点")

print("== 10. 任务标记 ==")
op("task.done", id=tid, done=True)
op("task.hide", id=tid, hidden=True)
t = next(t for t in state()["tasks"] if t["id"] == tid)
check(t["done"] and t["hidden"], "done+hidden 本地标记")
op("task.done", id=tid, done=False)
op("task.hide", id=tid, hidden=False)

print("== 11. fork / 归档 / 删除 + 关联清理 ==")
fork = op("system.fork", id=sysid, name="联调视图fork")["id"]
check(len(op("query", expr="")["ids"]) > 0, "fork 后原系统仍可查")
op("system.archive", id=fork, archived=True)
op("system.archive", id=fork, archived=False)
op("system.delete", id=fork)
op("system.delete", id=sysid)
t = next(t for t in state()["tasks"] if t["id"] == tid)
check(sysid not in t["systems"], "删系统后任务关联被清理")
op("task.delete", id=tid)
op("system.delete", id=other)

print("== 12. 同步期间并发 state ==")
times = []
def bg_sync():
    op("tasks.sync")
th = threading.Thread(target=bg_sync)
th.start()
time.sleep(0.3)
for _ in range(3):
    t0 = time.time()
    st, _ = get("/api/state")
    times.append(time.time() - t0)
    check(st == 200, f"同步中 state 200（{times[-1]*1000:.0f}ms）")
    time.sleep(0.4)
th.join()
check(max(times) < 3, "同步期间无请求被拖死")

print(f"\n{'ALL PASSED' if failed == 0 else 'FAILURES'}: {passed} ok, {failed} fail")
sys.exit(1 if failed else 0)
