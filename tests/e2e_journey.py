#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""taglens v2 端到端旅程：打一个正在运行的服务，像 UI 一样走一遍。

用法:
    python tests/e2e_journey.py [port] [--with-lark]

默认只走本地 op（CI 友好）；--with-lark 追加真实 lark-cli 拉取（需要本机
已认证的飞书环境）。脚本自己清理自己创建的东西，跑完池子/透镜/任务数量
应回到起点。
"""
import json
import sys
import urllib.request

PORT = 8787
WITH_LARK = False
for a in sys.argv[1:]:
    if a == "--with-lark":
        WITH_LARK = True
    elif a.isdigit():
        PORT = int(a)
BASE = f"http://127.0.0.1:{PORT}"

ok_n = 0
fail_n = 0


def check(name, cond, extra=""):
    global ok_n, fail_n
    if cond:
        ok_n += 1
        print(f"  ok  {name}")
    else:
        fail_n += 1
        print(f"FAIL  {name}  {extra}")


def http(path, data=None, headers=None, raw=False):
    req = urllib.request.Request(BASE + path, data=data, headers=headers or {})
    with urllib.request.urlopen(req, timeout=120) as r:
        body = r.read()
        return (r.status, body) if raw else (r.status, json.loads(body))


def op(opname, **kw):
    kw["op"] = opname
    payload = json.dumps(kw, ensure_ascii=False).encode("utf-8")
    _, j = http("/api/op", payload, {"Content-Type": "application/json"})
    return j


def state():
    _, j = http("/api/state")
    return j


def by_label(st, label):
    return next((i for i in st["items"] if i["label"] == label), None)


def main():
    print(f"== taglens v2 e2e @ {BASE} ==")

    # 1. 静态资源
    for p in ("/", "/app.js", "/style.css"):
        code, _ = http(p, raw=True)
        check(f"GET {p} -> 200", code == 200)

    st0 = state()
    check("state.version == 2", st0.get("version") == 2)
    # v5：透镜就是标签，新库默认「无透镜」（看全部），active 为空是正常的
    check("默认无过滤器（看全部）", st0.get("active") == "")
    check("过滤器是对象数组", isinstance(st0.get("lenses"), list))
    base_items = len(st0["items"])
    base_sys = len(st0["lenses"])
    check("任务概念已退役（state 里没有 tasks）", "tasks" not in st0)

    made_items, made_sys, made_lenses = [], [], []
    try:
        # 2. 中文条目字节级完好
        r = op("item.add", label="通路联调·记录①", ref="", kind="text",
               note="第一行\n第二行")
        made_items.append(r["id"])
        st = state()
        it = next(i for i in st["items"] if i["id"] == r["id"])
        check("中文 label 完好", it["label"] == "通路联调·记录①")
        check("多行 note 完好", it["note"] == "第一行\n第二行")

        # 3. addmany 按 ext 幂等 upsert
        r = op("item.addmany", items=[
            {"label": "外部A", "ref": "https://a", "kind": "url", "note": "", "ext": "e2e:a"},
            {"label": "外部B", "ref": "https://b", "kind": "url", "note": "", "ext": "e2e:b"},
        ])
        check("addmany 首次全新增", r["added"] == 2 and r["updated"] == 0)
        made_items += r["ids"]
        r = op("item.addmany", items=[
            {"label": "外部A·改", "ref": "https://a2", "kind": "url", "note": "n", "ext": "e2e:a"},
        ])
        check("addmany 再来是刷新不是重复", r["added"] == 0 and r["updated"] == 1)
        st = state()
        check("ext 刷新生效", by_label(st, "外部A·改") is not None and by_label(st, "外部A") is None)
        check("池子没有重复", len(st["items"]) == base_items + 3)

        # 4. 批量打标签 + 标签给标签打标签
        ids2 = [made_items[1], made_items[2]]
        r = op("tag.apply", items=ids2, label="e2e状态:进行中")
        tag1 = r["id"]
        made_items.append(tag1)
        check("批量打标签 applied=2", r["applied"] == 2 and not r["errors"])
        r = op("tag.apply", items=[tag1], label="e2e状态:*未完成")
        tag2 = r["id"]
        made_items.append(tag2)
        st = state()
        check("直接标签出现在 state.items[].tags",
              tag1 in next(i for i in st["items"] if i["id"] == ids2[0])["tags"])
        check("闭包出现在 effective",
              tag2 in next(i for i in st["items"] if i["id"] == ids2[0])["effective"])

        # 5. 查询：闭包 / name: / 排除 / assertedOnly
        r = op("query", expr='"e2e状态:*未完成"')
        check("按上级标签查询命中下级（传递）", ids2[0] in r["ids"] and ids2[1] in r["ids"])
        r = op("query", expr='name:外部* -is:tag')
        check("name: 通配查询", ids2[0] in r["ids"] and ids2[1] in r["ids"])
        op("edge.add", child=made_items[0], parent=tag2,
           source="model:e2e@1", confidence=0.5)
        r = op("query", expr='"e2e状态:*未完成"', assertedOnly=True)
        check("assertedOnly 滤掉 AI 推断边", made_items[0] not in r["ids"])
        r = op("query", expr='"e2e状态:*未完成"')
        check("不过滤时 AI 边参与", made_items[0] in r["ids"])
        op("edge.del", child=made_items[0], parent=tag2)

        # 6. 成环拒绝
        r = op("edge.add", child=tag2, parent=tag1)
        check("成环被拒且报路径", r["ok"] is False and "循环" in r["error"])

        # 7. 只有标签能作父：内容条目当标签用要被拒
        r = op("edge.add", child=tag1, parent=made_items[1])  # 外部B 是 url
        check("内容条目不能当标签", r["ok"] is False and "不是标签" in r["error"])
        # 同名文件不会被 tag.apply 捡走：先造一个与标签同名的 url 条目
        r = op("item.add", label="e2e状态:进行中", ref="https://x", kind="url")
        made_items.append(r["id"])
        r = op("tag.apply", items=[made_items[0]], label="e2e状态:进行中")
        check("tag.apply 仍解析到标签而非同名文件", r["id"] == tag1)
        op("edge.del", child=made_items[0], parent=tag1)

        # 7b. meta 随 addmany 入库并可回读
        r = op("item.addmany", items=[{
            "label": "带meta的日程", "ref": "https://applink.feishu.cn/e/9",
            "kind": "lark-event", "note": "", "ext": "e2e:ev9",
            "meta": {"date": "08-09", "start": "08-09 10:00", "end": "08-09 11:00",
                     "organizer": "测试员"}}])
        made_items += r["ids"]
        st = state()
        ev = next(i for i in st["items"] if i["ext"] == "e2e:ev9")
        check("meta 入库回读", ev["meta"].get("organizer") == "测试员" and
              ev["meta"].get("date") == "08-09")

        # 8. v6 合同：透镜 = 过滤器（一组挑进来的项，标签和普通项都收）
        st_before = state()
        edges_before = len(st_before["edges"])
        r = op("lens.add", name="e2e过滤器", items=[tag1])
        f1 = r["id"]
        made_lenses.append(f1)
        st = state()
        f = next(x for x in st["lenses"] if x["id"] == f1)
        check("过滤器落库", f["name"] == "e2e过滤器" and f["members"] == [tag1])
        check("建过滤器不改关系", len(st["edges"]) == edges_before)
        r = op("lens.add", name="   ")
        check("过滤器名不能空", r["ok"] is False and "不能为空" in r["error"])

        # 8b. 成员：标签和普通项都能进；重复加幂等；能单独移出
        op("lens.additem", id=f1, items=[made_items[0]])
        f = next(x for x in state()["lenses"] if x["id"] == f1)
        check("普通项也能当成员", set(f["members"]) == {tag1, made_items[0]})
        op("lens.additem", id=f1, items=[tag1])
        f = next(x for x in state()["lenses"] if x["id"] == f1)
        check("重复加是幂等的", len(f["members"]) == 2)
        op("lens.delitem", id=f1, items=[made_items[0]])
        f = next(x for x in state()["lenses"] if x["id"] == f1)
        check("成员可以单独移出", f["members"] == [tag1])
        r = op("lens.additem", id=f1, items=["ghost"])
        check("成员必须是真实条目", r["ok"] is False and "条目不存在" in r["error"])

        # 8c. 选中 / 「无」；改名
        op("lens.activate", id=f1)
        st = state()
        check("选中的是过滤器 id", st["active"] == f1)
        check("选中不动关系", len(st["edges"]) == edges_before)
        r = op("lens.activate", id=tag1)
        check("标签不是过滤器 id", r["ok"] is False and "不存在" in r["error"])
        op("lens.rename", id=f1, name="e2e过滤器·改")
        f = next(x for x in state()["lenses"] if x["id"] == f1)
        check("过滤器能改名", f["name"] == "e2e过滤器·改")
        op("lens.activate", id="")
        check("「无」是合法选择", state()["active"] == "")

        # 9. 排序 + 删除；删掉成员条目，过滤器里跟着剪掉
        r = op("lens.add", name="e2e过滤器2", items=[])
        f2 = r["id"]
        made_lenses.append(f2)
        check("顺序 = 建出来的顺序",
              [x["id"] for x in state()["lenses"]][-2:] == [f1, f2])
        op("lens.move", id=f2, before=f1)
        check("可以拖动排序", [x["id"] for x in state()["lenses"]][-2:] == [f2, f1])
        tag_b = op("tag.apply", items=[], label="e2e待删标签")["id"]
        op("lens.additem", id=f2, items=[tag_b])
        op("item.delete", ids=[tag_b])
        f = next(x for x in state()["lenses"] if x["id"] == f2)
        check("成员被删 -> 从过滤器里剪掉", f["members"] == [])
        op("lens.activate", id=f2)
        op("lens.del", id=f2)
        made_lenses.remove(f2)
        st = state()
        check("删掉的正好是选中的 -> 退回「无」", st["active"] == "")
        check("过滤器能删", f2 not in [x["id"] for x in st["lenses"]])

        # 9b. v6 规则：标签父子互斥
        big = op("tag.apply", items=[], label="e2eZ")["id"]
        small = op("tag.apply", items=[], label="e2eZ子")["id"]
        op("tag.apply", items=[small], label="e2eZ")          # e2eZ子 挂到 e2eZ 下
        doc = op("item.add", label="e2e父子测试", ref="", kind="text")["id"]
        made_items.append(doc)
        op("tag.apply", items=[doc], label="e2eZ")            # 先挂笼统的
        r = op("tag.apply", items=[doc], label="e2eZ子")       # 再挂具体的 -> 取代
        check("更具体的标签取代上级", r["replaced"] == ["e2eZ"])
        it = next(i for i in state()["items"] if i["id"] == doc)
        check("只剩具体的那个标签", it["tags"] == [small])
        r = op("tag.apply", items=[doc], label="e2eZ")        # 反过来 -> 拒绝
        check("已有子标签时打父标签失败",
              r["applied"] == 0 and any("e2eZ子" in e for e in r["errors"]))
        op("item.delete", ids=[doc, small, big])
        made_items.remove(doc)

        # 10-11. 任务这套概念已删（v2.14）：task.* 一律是未知 op
        r = op("task.create", title="不该存在")
        check("task.create 已退役", r["ok"] is False and "未知操作" in r["error"])
        r = op("task.linksystem", id="x", system="y")
        check("task.linksystem 已退役", r["ok"] is False and "未知操作" in r["error"])

        # 11b. 飞书文档正文 op：空链接要报人话（不打网络也能验）
        r = op("lark.doc", url="")
        check("lark.doc 空链接报人话", r["ok"] is False and "缺少文档链接" in r["error"])

        # 11c. 工作区 / 外部程序（v2.17）：坏输入要报人话，别静默
        r = op("fs.list", path="C:/definitely/not/a/dir")
        check("fs.list 坏路径报人话", r["ok"] is False and "不是一个目录" in r["error"])
        r = op("fs.list", path=".")
        check("fs.list 能读当前目录", r["ok"] and any(e["name"] == "web" for e in r["entries"]))
        r = op("sh.run", exe="")
        check("sh.run 空程序名报人话", r["ok"] is False and "没给要运行" in r["error"])
        r = op("sh.run", exe="definitely-not-a-program-xyz.exe")
        check("sh.run 起不来报人话", r["ok"] is False and "起不来" in r["error"])

        # 12. item.open 无 ref 的友好报错
        r = op("item.open", id=made_items[0])
        check("open 无 ref 报人话", r["ok"] is False and "没有可打开" in r["error"])

        # 13. 图片资产上传 + 回读
        png = (b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01"
               b"\x08\x06\x00\x00\x00\x1f\x15\xc4\x89\x00\x00\x00\rIDATx\x9cc\xfc\xcf"
               b"\xc0\x50\x0f\x00\x04\x85\x01\x80\x84\xa9\x8c!\x00\x00\x00\x00IEND"
               b"\xaeB`\x82")
        _, up = http("/api/asset", png, {"Content-Type": "image/png"})
        check("asset 上传", up["ok"] and up["path"].startswith("assets/"))
        code, body = http("/" + up["path"], raw=True)
        check("asset 能回读且字节一致", code == 200 and body == png)

        # 14. 未知 op
        r = op("nope.zzz")
        check("未知 op 报人话", r["ok"] is False and "未知操作" in r["error"])

        # 15. lark（可选）
        if WITH_LARK:
            r = op("lark.fetch", what="todo")
            check("lark 待办拉取", r["ok"] and isinstance(r.get("candidates"), list))
            r = op("lark.fetch", what="msgs", query="")
            check("消息空关键词报人话", r["ok"] is False and "关键词" in r["error"])
        else:
            print("  --  跳过 lark（用 --with-lark 开启）")

    finally:
        # 清理：删掉本脚本造的一切
        for fid in made_lenses:
            op("lens.del", id=fid)
        alive = {i["id"] for i in state()["items"]}
        dead = [i for i in made_items if i in alive]
        if dead:
            op("item.delete", ids=dead)

    st = state()
    check("池子回到起点", len(st["items"]) == base_items,
          f'{len(st["items"])} != {base_items}')
    check("过滤器回到起点", len(st["lenses"]) == base_sys)

    print()
    if fail_n:
        print(f"FAILED: {ok_n} ok, {fail_n} fail")
        return 1
    print(f"ALL PASSED: {ok_n} ok, 0 fail")
    return 0


if __name__ == "__main__":
    sys.exit(main())
