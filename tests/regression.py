import json
import time
import os
if os.name == "nt":
    import msvcrt
else:
    import fcntl
from datetime import datetime
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
exe = Path(sys.argv[1]).resolve().as_posix()
package = "hajimu_log"


def run(source, name="case.jp"):
    (work / name).write_text(source, encoding="utf-8")
    proc = subprocess.run([exe, name], cwd=work, text=True,
                          capture_output=True, timeout=15)
    assert proc.returncode == 0, (proc.stdout, proc.stderr)
    return proc.stdout.splitlines()


with tempfile.TemporaryDirectory(dir=root) as folder:
    work = Path(folder)
    shutil.copy(root / (package + ".hjp"), work)
    assert run((root / "examples/quickstart.jp").read_text()) == ["真"]
    assert run((root/"examples/advanced.jp").read_text(),"advanced.jp")==["[REDACTED]","1","150","2"]
    assert run((root/"examples/workflow.jp").read_text(),"workflow.jp")==["3","1","2","86","1","3"]
    assert [json.loads(line)["fields"]["所要時間"] for line in
            (work/"workflow.jsonl").read_text().splitlines()]==[30,50,90]
    assert "見本" not in (work/"advanced.jsonl").read_text()
    example = (root/"README.md").read_text().split("## 階層別のマスクとログ検索",1)[1]
    source = example.split("```text\n",1)[1].split("```",1)[0]
    assert run(source.replace('"hajimu_log"','"./hajimu_log.hjp"')) == ["42","[REDACTED]","再試行"]

    def event(path):
        data = json.loads((work / path).read_text())
        datetime.strptime(data["timestamp"], "%Y-%m-%dT%H:%M:%S.%fZ")
        return data

    assert event("app.jsonl")["fields"] == {"service":"注文","id":42}
    out = run(r'''取り込む "./hajimu_log.hjp" として L
変数 h = L["open"]("日本語.log", "警告")
表示(L["enabled"](h,"info"))
表示(L["debug"](h,"skip"))
表示(L["レベル設定"](h,"DEBUG"))
表示(L["有効"](h,"debug"))
表示(L["set_context"](h, {"k":1,"a":2}))
表示(L["write"](h, "warning", "a\nb", {"k":[真,"x"]}))
表示(L["rotate"](h))
表示(L["回転"](h))
表示(L["set_level"](h,"off"))
表示(L["致命"](h,"skip"))
表示(L["close"](h))
表示(is_null(L["info"](h,"closed")))
表示(L["error_info"]()[0])''')
    assert out == ["偽","偽","真","真","真","真","真","偽","真","偽","真","真",package], out
    data = event("日本語.log.1")
    assert data["level"] == "warn" and data["message"] == "a\nb"
    assert data["fields"] == {"a":2,"k":[True,"x"]}
    assert not (work/"日本語.log").exists()

    init = '''取り込む "./hajimu_log.hjp" として L
変数 h = L["開く"]("r.log","trace")
'''
    out = run(init + '''表示(L["set_rotation"](h,1,2))
表示(L["trace"](h,"1"))
表示(L["デバッグ"](h,"2"))
表示(L["情報"](h,"3"))
表示(L["warn"](h,"4"))
表示(L["error"](h,"5"))
表示(L["fatal"](h,"6"))
表示(L["閉じる"](h))''')
    assert out == ["真"]*8, out
    assert [event("r.log"+s)["message"] for s in ("",".1",".2")] == ["6","5","4"]
    assert not (work/"r.log.3").exists()
    (work/"r.log.3").mkdir()
    for case in ['set_rotation"](h,-1,1)', '回転設定"](h,1,0)', 'set_rotation"](h,1,101)',
                 'open"]("missing/out","info")', 'open"]("a","other")', 'rotate"](h)',
                 'set_level"](h,"bad")', 'write"](h,"off","msg",{})',
                 '記録"](h,"info","msg",[])', 'close"](999)']:
        out = run(init + f'''表示(is_null(L["{case}))
表示(L["エラー"]())''')
        assert out[0] == "真" and out[1], (case,out)
    assert event("r.log")["message"] == "6"
    out = run(init + '''表示(L["回転設定"](h,0,1))
表示(L["警告"](h,"7"))''')
    assert out == ["真","真"] and len((work/"r.log").read_text().splitlines()) == 2
    # All records below have equal byte length, including the fixed-width timestamp.
    init = init.replace("r.log","exact.log")
    assert run(init + '表示(L["info"](h,"a"))') == ["真"]
    size = (work/"exact.log").stat().st_size
    assert run(init + f'''L["set_rotation"](h,{2*size},1)
表示(L["info"](h,"b"))
表示(L["info"](h,"c"))''') == ["真","真"]
    assert (work/"exact.log.1").stat().st_size == 2*size
    assert event("exact.log")["message"] == "c"

    # Hold the same advisory lock while starting all writers.
    writers = []
    expected = []
    try:
        with (work/"shared.log.lock").open("w+b") as barrier:
            if os.name == "nt":
                msvcrt.locking(barrier.fileno(), msvcrt.LK_LOCK, 1)
            else:
                fcntl.flock(barrier, fcntl.LOCK_EX)
            for worker in range(6):
                script = work / f"worker{worker}.jp"
                lines = [init.replace("exact.log","shared.log"), 'L["set_rotation"](h,512,100)']
                for index in range(40):
                    ident = f"{worker}:{index:02}"
                    expected.append(ident)
                    lines.append(f'表示(L["info"](h,"{ident}"))')
                    if index == 18:
                        lines.append('表示(is_null(L["rotate"](h)))')
                script.write_text("\n".join(lines))
                writers.append(subprocess.Popen([exe,script.name],cwd=work,text=True,
                                                stdout=subprocess.PIPE,stderr=subprocess.PIPE))
            time.sleep(0.2)
            assert not (work/"shared.log").exists()
        for proc in writers:
            output, err = proc.communicate(timeout=20)
            assert proc.returncode == 0 and output.splitlines()==["真"]*19+["偽"]+["真"]*21, (output,err)
    finally:
        for proc in writers:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    actual = []
    for path in work.glob("shared.log*"):
        if path.suffix == ".lock":
            continue
        assert 0 < path.stat().st_size <= 512
        actual.extend(json.loads(line)["message"] for line in path.read_text().splitlines())
    assert sorted(actual) == sorted(expected)
    # 並行書き込み後の全世代を記録順に読めることを確認する。
    out = run(init.replace("exact.log","shared.log") + '''L["set_rotation"](h,512,100)
表示(長さ(L["tail"](h,1000)))
表示(長さ(L["query"](h,"warn",{},1000)))''')
    assert out==[str(len(expected)),"0"], out
    if os.name=="nt":
        (work/"invalid.log.lock").mkdir()
    else:
        (work/"invalid.log.lock").symlink_to("shared.log")
    assert run('取り込む "./hajimu_log.hjp" として L\n表示(is_null(L["open"]("invalid.log","info")))') == ["真"]
    out = run('''取り込む "./hajimu_log.hjp" として L
変数 h = L["open"]("masked.log","debug")
表示(L["set_context"](h,{"Token":"secret1","user":"abc"}))
表示(L["マスク設定"](h,["token","Password","秘密"]))
表示(is_null(L["set_redaction"](h,["new",""])))
表示(is_null(L["set_redaction"](h,[1])))
表示(L["set_rotation"](h,1,2))
表示(L["write"](h,"info","first",{"items":[{"PASSWORD":"secret2","秘密":{"v":"secret3"}}]}))
表示(L["info"](h,"second"))
表示(L["set_redaction"](h,[]))
表示(L["info"](h,"third"))''')
    assert out==["真"]*9, out
    first = event("masked.log.2")["fields"]
    assert first=={"Token":"[REDACTED]","user":"abc",
                   "items":[{"PASSWORD":"[REDACTED]","秘密":"[REDACTED]"}]}, first
    assert event("masked.log.1")["fields"]["Token"]=="[REDACTED]"
    assert event("masked.log")["fields"]["Token"]=="secret1"

    # パス指定は配列内にも適用し、同名の別階層は残す。失敗時は前の設定を維持。
    history = '''取り込む "./hajimu_log.hjp" として L
変数 h = L["open"]("履歴.jsonl","trace")
'''
    out = run(history + '''表示(長さ(L["末尾"](h,3)))
表示(L["共通項目"](h,{"id":7,"actor":{"id":"demo","role":"dev"},"items":[[{"id":"demo","x":2}]]}))
表示(L["マスク設定"](h,["private"]))
表示(L["パスマスク設定"](h,[["Actor","ID"],["items","id"],["a.b","値"]]))
表示(is_null(L["set_redaction_paths"](h,[["id"],[""]])))
表示(is_null(L["set_redaction_paths"](h,[[]])))
表示(is_null(L["set_redaction_paths"](h,[["items",0]])))
表示(L["write"](h,"warn","one",{"a.b":{"値":{"k":"demo"}},"ok":真,"Private":"demo"}))
表示(L["回転"](h))
表示(L["tail"](h,1)[0]["message"])
表示(L["set_redaction_paths"](h,[]))
表示(L["記録"](h,"error","two",{"tags":[1,2],"Private":"demo"}))
表示(L["情報"](h,"three"))
表示(L["rotate"](h))
表示(L["致命"](h,"four"))
表示(L["close"](h))''')
    assert out==["0"]+["真"]*8+["one"]+["真"]*6, out
    first = event("履歴.jsonl.2")["fields"]
    assert first=={"id":7,"actor":{"id":"[REDACTED]","role":"dev"},
                   "items":[[{"id":"[REDACTED]","x":2}]],"ok":True,
                   "a.b":{"値":"[REDACTED]"},"Private":"[REDACTED]"}, first
    second = json.loads((work/"履歴.jsonl.1").read_text().splitlines()[0])["fields"]
    assert second["actor"]["id"]=="demo" and second["Private"]=="[REDACTED]"
    before = (work/"履歴.jsonl").read_bytes()
    out = run(history + '''L["set_level"](h,"off")
変数 rows = L["末尾"](h,3)
表示(長さ(rows))
表示(rows[0]["message"])
表示(rows[1]["message"])
表示(rows[2]["level"])
表示(rows[0]["fields"]["tags"][1])
変数 hits = L["検索"](h,"警告",{"id":7,"actor":{"role":"dev"}},2)
表示(hits[0]["message"])
表示(hits[1]["message"])
表示(L["query"](h,"trace",{"tags":[1,2]},9)[0]["message"])
表示(長さ(L["query"](h,"trace",{"tags":[1]},9)))
表示(長さ(L["query"](h,"trace",{"ok":1},9)))
表示(長さ(L["query"](h,"trace",{"id":"7"},9)))
表示(L["query"](h,"trace",{"ok":真},9)[0]["fields"]["actor"]["id"])
L["set_redaction_paths"](h,[["actor","id"]])
L["set_redaction"](h,["role"])
表示(長さ(L["query"](h,"trace",{"actor":{"id":"demo"}},9)))
表示(長さ(L["query"](h,"trace",{"actor":{"id":"[REDACTED]"}},9)))
表示(L["tail"](h,1)[0]["fields"]["actor"]["role"])
L["set_rotation"](h,0,1)
表示(長さ(L["tail"](h,9)))''')
    assert out==["3","two","three","fatal","2","two","four","two","0","0","0",
                 "[REDACTED]","0","4","[REDACTED]","3"], out
    assert (work/"履歴.jsonl").read_bytes()==before

    # 子は親のマスク・レベル・回転設定を継承し、その後は別々に変更できる。
    child = history.replace("履歴.jsonl","child.jsonl")
    out = run(child + '''L["set_context"](h,{"app":"demo","request":"parent","meta":{"id":1}})
L["set_redaction_paths"](h,[["meta","id"]])
L["set_rotation"](h,1,2)
L["set_level"](h,"warn")
変数 c = L["with_context"](h,{"request":"child"})
L["set_redaction_paths"](h,[])
L["set_level"](h,"trace")
表示(L["info"](c,"skip"))
表示(L["info"](h,"parent"))
表示(L["close"](h))
表示(L["write"](c,"warn","child",{"status":200}))
変数 both = L["query_range"](c,{},10)
表示(both[0]["fields"]["request"])
表示(both[0]["fields"]["meta"]["id"])
表示(both[1]["fields"]["app"])
表示(both[1]["fields"]["request"])
表示(both[1]["fields"]["meta"]["id"])''')
    assert out==["偽","真","真","真","parent","[REDACTED]","demo","child","[REDACTED]"], out
    # 親が解除して保存した値も、子から読み出すと子のマスクがかかる。
    assert event("child.jsonl.1")["fields"]["meta"]["id"]==1
    assert event("child.jsonl")["fields"]["meta"]["id"]=="[REDACTED]"

    # 日付境界と記録時刻の逆転を含む2世代。実時計・ローカルのタイムゾーンには依存しない。
    def row(ms, severity, value, group, team="east"):
        stamp = f"2024-02-29T23:59:59.{ms:03d}Z" if ms<1000 else "2024-03-01T00:00:00.000Z"
        fields = {"team":{"name":team,"n":2}}
        if ms!=994:
            fields.update({"http":[{"ms":value}],"group":group})
        return {"timestamp":stamp,"level":severity,"message":str(ms),"fields":fields}

    def write_rows(name, rows):
        (work/name).write_bytes(b"".join(json.dumps(item).encode()+b"\n" for item in rows))

    # README の期間内に固定した記録で、実行日を問わず同じ集計を再現する。
    demo = [json.loads(line) for line in (work/"advanced.jsonl").read_text().splitlines()]
    write_rows("readme.jsonl",[dict(item,timestamp="2026-12-15T00:00:00.000Z") for item in demo])
    example = (root/"README.md").read_text().split("## 処理ごとの記録と期間集計",1)[1]
    source = example.split("```text\n",1)[1].split("```",1)[0]
    assert run(source.replace("advanced.jsonl","readme.jsonl"))==["2","150"]

    write_rows("range.jsonl.1",[row(990,"warn",-2.5,"ok"),row(991,"error",4.5,"ok"),
                               row(992,"warn","n/a",[0]),row(993,"info",100,"skip")])
    write_rows("range.jsonl",[row(999,"warn",1,"1"),row(995,"error",None,1),
                             row(994,"fatal",None,None),row(996,"warn",True,True),
                             row(997,"warn",100,"skip","west"),row(1000,"warn",100,"skip"),
                             row(989,"warn",100,"skip")])
    scoped = history.replace("履歴.jsonl","range.jsonl")+'''変数 opts = {"from":"2024-02-29T23:59:59.990Z","until":"2024-03-01T00:00:00.000Z","min_level":"警告","fields":{"team":{"name":"east"}}}
変数 metric = ["http",0,"ms"]
'''
    out=run(scoped+'''変数 allrows = L["期間検索"](h,opts,20)
表示(長さ(allrows))
表示(allrows[0]["message"])
表示(L["query_range"](h,opts,2)[0]["message"])
表示(allrows[6]["message"])
変数 summary = L["stats"](h,opts,metric)
表示(summary["total"])
表示(summary["levels"]["warn"])
表示(summary["levels"]["error"])
表示(summary["levels"]["fatal"])
表示(summary["levels"]["debug"])
表示(summary["count"])
表示(summary["missing"])
表示(summary["non_numeric"])
表示(summary["sum"])
表示(summary["min"])
表示(summary["max"])
表示(summary["mean"])
変数 groups = L["count_by"](h,opts,["group"])
表示(groups["total"])
表示(groups["non_scalar"])
表示(groups["missing"])
表示(長さ(groups["groups"]))
表示(groups["groups"][0]["value"])
表示(groups["groups"][0]["count"])
L["set_redaction"](h,["group","ms"])
変数 masked = L["項目別件数"](h,opts,["group"])
表示(masked["groups"][0]["value"])
表示(masked["groups"][0]["count"])
表示(長さ(masked["groups"]))
変数 hidden = L["数値統計"](h,opts,metric)
表示(hidden["non_numeric"])
表示(hidden["sum"])
表示(is_null(hidden["mean"]))
表示(is_null(hidden["max"]))
表示(is_null(hidden["min"]))
表示(L["stats"](h,{"fields":{"group":"ok"}},metric)["total"])''')
    assert out==["7","990","994","996","7","4","2","1","0","3","1","3","3","-2.5","4.5","1",
                 "7","1","1","4","ok","2","[REDACTED]","6","1","6","0","真","真","真","0"], out

    # 時刻逆転と日付境界を含む履歴を UTC 順に集計し、欠損をゼロ扱いしない。
    out=run(scoped+'''変数 daily = L["time_series"](h,{},metric,"日")
表示(daily["total"])
表示(長さ(daily["buckets"]))
表示(daily["buckets"][0]["start"])
表示(daily["buckets"][0]["total"])
表示(daily["buckets"][1]["mean"])
変数 series = L["時系列統計"](h,opts,metric,"second")
表示(series["buckets"][0]["start"])
表示(series["buckets"][0]["levels"]["warn"])
表示(series["buckets"][0]["missing"])
表示(series["buckets"][0]["non_numeric"])
表示(series["buckets"][0]["mean"])
表示(L["time_series"](h,opts,metric,"minute")["buckets"][0]["start"])
表示(L["time_series"](h,opts,metric,"hour")["buckets"][0]["start"])
変数 by = L["group_stats"](h,opts,metric,["group"])
表示(長さ(by["groups"]))
表示(by["missing_group"])
表示(by["non_scalar_group"])
変数 east = L["項目別統計"](h,opts,metric,["team","name"])["groups"][0]
表示(east["value"])
表示(east["sum"])
表示(east["levels"]["error"])
表示(east["count"])
L["set_redaction"](h,["group","ms"])
変数 hidden = L["group_stats"](h,opts,metric,["group"])["groups"]
表示(長さ(hidden))
表示(hidden[0]["value"])
表示(is_null(hidden[0]["mean"]))''')
    assert out==["11","2","2024-02-29T00:00:00.000Z","10","100","2024-02-29T23:59:59.000Z",
                 "4","1","3","1","2024-02-29T23:59:00.000Z","2024-02-29T23:00:00.000Z",
                 "4","1","1","east","3","2","3","1","[REDACTED]","真"], out

    # 数値は -2.5, 1, 4.5。境界値はその区間に含める。
    out=run(scoped+'''変数 q = L["percentiles"](h,opts,metric,[100,0,25,50,75,25])
表示(q["count"])
表示(q["non_numeric"])
表示(q["missing"])
表示(q["values"][0])
表示(q["values"][1])
表示(q["values"][2])
表示(q["values"][3])
表示(q["values"][4])
表示(q["values"][5])
変数 dist = L["histogram"](h,opts,metric,[-2.5,0,1])
表示(dist["total"])
表示(dist["bounds"][0])
表示(dist["bins"][0])
表示(dist["bins"][1])
表示(dist["bins"][2])
表示(dist["bins"][3])
変数 fatalOnly = {"min_level":"fatal"}
表示(is_null(L["百分位数"](h,fatalOnly,metric,[95])["values"][0]))
表示(L["度数分布"](h,fatalOnly,metric,[0])["count"])
表示(長さ(L["time_series"](h,{"from":"2025-01-01T00:00:00.000Z"},metric,"day")["buckets"]))
変数 files = L["inspect_generations"](h)
表示(長さ(files))
表示(files[0]["bytes"])
表示(files[0]["earliest"])
表示(files[0]["latest"])
表示(files[1]["generation"])
表示(files[1]["total"])''')
    assert out==["3","3","1","4.5","-2.5","-0.75","1","2.75","-0.75","7","-2.5","1","0","1","1",
                 "真","0","0","2",str((work/"range.jsonl").stat().st_size),
                 "2024-02-29T23:59:59.989Z","2024-03-01T00:00:00.000Z","1","4"], out

    # 一括記録は入力を全件検査し、成功時だけ閾値・回転・マスクを適用する。
    batch=history.replace("履歴.jsonl","batch.jsonl")
    out=run(batch+'''L["set_level"](h,"info")
変数 good = ["warn","first",{"id":1}]
表示(is_null(L["write_batch"](h,[good,["info","dummy",[]]])))
表示(L["last_error"]())
表示(is_null(L["一括記録"](h,[good,["debug",1,{}]])))
変数 empty = L["世代点検"](h)[0]
表示(empty["total"])
表示(is_null(empty["earliest"]))
L["set_context"](h,{"id":0,"team":"test"})
L["set_redaction"](h,["id"])
L["set_rotation"](h,1,2)
表示(L["write_batch"](h,[good,["debug","skip",{}],["error","second",{}]]))
表示(L["write_batch"](h,[["trace","skip",{}]]))
表示(長さ(L["inspect_generations"](h)))''')
    assert out[0]=="真" and out[1].startswith("記録2:") and "dummy" not in out[1], out
    assert out[2:]==["真","0","真","2","0","2"], out
    assert event("batch.jsonl.1")["message"]=="first" and event("batch.jsonl")["message"]=="second"
    for name in ["batch.jsonl.1","batch.jsonl"]:
        assert event(name)["fields"]=={"id":"[REDACTED]","team":"test"}
    (work/"batch.jsonl.2").write_bytes(b'{"dummy_unfinished":\n')
    out=run(batch+'''表示(is_null(L["世代点検"](h)))
表示(L["last_error"]())''')
    assert out[0]=="真" and out[1].startswith("世代2:") and "dummy" not in out[1], out

    # 直近1000件の検索上限で統計が打ち切られないことと補正加算を検査する。
    many=history.replace("履歴.jsonl","many.jsonl")
    write_rows("many.jsonl",[row(990,"info",0.5,i) for i in range(1025)])
    out=run(many+'''表示(長さ(L["query_range"](h,{},1000)))
変数 summary = L["stats"](h,{},["http",0,"ms"])
表示(summary["count"])
表示(summary["sum"])
表示(is_null(L["count_by"](h,{},["group"])))''')
    assert out==["1000","1025","512.5","真"], out
    out=run(many+'''変数 metric = ["http",0,"ms"]
表示(is_null(L["group_stats"](h,{},metric,["group"])))
表示(L["percentiles"](h,{},metric,[50])["count"])
表示(L["histogram"](h,{},metric,[0.5])["bins"][0])''')
    assert out==["真","1025","1025"], out
    write_rows("many.jsonl",[row(990,"warn",v,1) for v in [-1e308,1e308]])
    assert run(many+'表示(L["percentiles"](h,{},["http",0,"ms"],[50])["values"][0])')==["0"]
    write_rows("many.jsonl",[row(990,"info",v,None) for v in [1e20,1,-1e20]])
    out=run(many+'''表示(L["stats"](h,{},["http",0,"ms"])["sum"])
変数 g = L["count_by"](h,{},["group"])
表示(is_null(g["groups"][0]["value"]))
表示(g["groups"][0]["count"])''')
    assert out==["1","真","3"], out
    write_rows("many.jsonl",[row(990,"warn",1e308,1)]*2)
    assert run(many+'表示(is_null(L["stats"](h,{},["http",0,"ms"])))')==["真"]
    write_rows("many.jsonl",[dict(row(990,"info",1,1),timestamp="invalid_dummy_time")])
    out=run(many+'''表示(is_null(L["期間検索"](h,{},1)))
表示(L["last_error"]())''')
    assert out[0]=="真" and out[1] and "dummy" not in out[1], out
    for call in ['time_series"](h,opts,metric,"week")','時系列統計"](h,{},[],"hour")',
                 'group_stats"](h,opts,metric,[])','項目別統計"](h,{},metric,["g",-1])',
                 'percentiles"](h,opts,metric,[101])','百分位数"](h,opts,metric,[-1])',
                 'percentiles"](h,{},metric,[])','histogram"](h,opts,metric,[1,1])',
                 'histogram"](h,opts,metric,[1,0])','度数分布"](h,opts,metric,["1"])',
                 'write_batch"](h,[])','一括記録"](h,[["off","msg",{}]])',
                 'write_batch"](L["open"]("stderr","info"),[["info","msg",{}]])',
                 'inspect_generations"](999)','世代点検"](L["open"]("stdout","info"))',
                 'query_range"](h,{"from":"2023-02-29T00:00:00.000Z"},1)',
                 '期間検索"](h,{"from":"2024-02-29T24:00:00.000Z"},1)',
                 'query_range"](h,{"until":"2024-02-29T00:00:00Z"},1)',
                 'query_range"](h,{"from":"2024-02-29T00:00:00.000Z","until":"2024-02-29T00:00:00.000Z"},1)',
                 'stats"](h,{"from":"2025-01-01T00:00:00.000Z","until":"2024-01-01T00:00:00.000Z"},metric)',
                 'query_range"](h,{"unknown":1},1)', 'query_range"](h,{"min_level":"off"},1)',
                 'query_range"](h,{"fields":[]},1)', 'query_range"](h,{},1001)',
                 'stats"](h,{},[])', '数値統計"](h,{},["x",-1])', 'count_by"](h,[],metric)',
                 '項目別件数"](h,opts,["a",0.25])', 'with_context"](h,[])', '子ロガー"](999,{})']:
        out=run(scoped+f'''表示(is_null(L["{call}))
表示(L["エラー情報"]()[0])
表示(L["last_error"]())''')
        assert out[:2]==["真",package] and out[2], (call,out)
    for call in ['tail"](h,0)', '末尾"](h,1001)', 'tail"](h,1.2)',
                 'query"](h,"off",{},1)', '検索"](h,"info",[],3)',
                 'query"](h,"info",{},-1)', 'tail"](L["open"]("stdout","info"),1)',
                 'tail"](999,1)', 'set_redaction_paths"](h,["wrong"])']:
        out = run(history + f'''表示(is_null(L["{call}))
表示(L["error_info"]()[0])
表示(L["last_error"]())''')
        assert out[:2]==["真",package] and out[2], (call,out)

    # ブロック境界、CRLF、最終改行なし。必要件数より前の破損行は読まない。
    sample = work/"read.jsonl"
    read = history.replace("履歴.jsonl","read.jsonl")
    entry = {"timestamp":"2026-12-30T00:00:00.000Z","level":"info","message":"last","fields":{}}
    last = json.dumps(entry).encode()
    large = json.dumps(dict(entry,message="あ"*9000,fields={"a":[None,True,1.5]}),
                       ensure_ascii=False).encode()
    sample.write_bytes(b"broken\n"+large+b"\r\n"+last)
    out = run(read + '''変数 found = L["tail"](h,2)
表示(長さ(found[0]["message"]))
表示(is_null(found[0]["fields"]["a"][0]))
表示(found[0]["fields"]["a"][1])
表示(found[0]["fields"]["a"][2])
表示(found[1]["message"])
表示(is_null(L["tail"](h,3)))''')
    assert out==["9000","真","真","1.5","last","真"], out
    for bad in [b'{"dummy_marker":', b'\n', b'{}', last+b'\x00',
                last.replace(b'last',b'\\u0000'), last.replace(b'last',b'\xff'),
                last.replace(b'info',b'off'), last.replace(b'{}',b'[]'),
                last.replace(b'{}',b'{"k":1,"k":2}'), last.replace(b'{}',b'{"k":9007199254740992}'),
                last.replace(b'{}',b'{"k":'+b'['*65+b']'*65+b'}'), b'x'*(1024*1024+1)]:
        sample.write_bytes(bad+b"\n"+last+b"\n")
        out = run(read + '''表示(is_null(L["query"](h,"trace",{},2)))
表示(L["エラー"]())
表示(L["tail"](h,1)[0]["message"])
表示(L["last_error"]() == "")''')
        assert out[0]=="真" and out[1] and "dummy_marker" not in out[1] and out[2:]==["last","真"], out

    # 大きな履歴の末尾は取得できるが、上限まで探して不足した場合は部分結果を返さない。
    block = json.dumps(dict(entry,message="x"*(256*1024))).encode()+b"\n"
    sample.write_bytes(block*64+last+b"\n")
    out = run(read + '''表示(L["tail"](h,1)[0]["message"])
表示(is_null(L["query"](h,"warn",{},1)))
表示(L["last_error"]())''')
    assert out[:2]==["last","真"] and "16 MiB" in out[2], out
    # 一致行があっても、未走査の世代を含む集計を成功扱いにしない。
    out = run(read + '''表示(is_null(L["stats"](h,{},["ms"])))
表示(L["last_error"]())
表示(is_null(L["count_by"](h,{},["group"])))
表示(L["last_error"]())''')
    assert out[::2]==["真","真"] and all("16 MiB" in msg for msg in out[1::2]), out
    sample.write_bytes((last.replace(b'{}',b'{"a":['+b'0,'*50000+b'0]}')+b'\n')*2)
    assert run(read+'表示(is_null(L["tail"](h,2)))')==["真"]
    before=sample.read_bytes()
    out=run(read+'''変数 nums = L["tail"](h,1)[0]["fields"]["a"]
変数 oversized = ["info","large",{"a":nums,"b":nums}]
表示(is_null(L["write_batch"](h,[["info","first",{}],oversized])))
表示(L["last_error"]())''')
    assert out[0]=="真" and out[1].startswith("記録2:") and sample.read_bytes()==before, out
    sample.write_bytes(last+b"\n")
    (work/"read.jsonl.1").write_bytes(last+b"\n")
    os.link(work/"read.jsonl.1",work/"read.alias")
    assert run(read+'''表示(L["tail"](h,1)[0]["message"])
表示(is_null(L["tail"](h,2)))''')==["last","真"]

    (work/"protected.log").write_text("old\n")
    (work/"protected.log.1").write_text("older\n")
    os.link(work/"protected.log.1",work/"other.log")
    out = run('''取り込む "./hajimu_log.hjp" として L
表示(is_null(L["open"]("other.log","info")))
変数 h = L["open"]("protected.log","info")
表示(L["set_rotation"](h,1,1))
表示(is_null(L["info"](h,"skip")))
表示(is_null(L["rotate"](h)))''')
    assert out==["真"]*4, out
    assert (work/"protected.log").read_text()=="old\n"
    assert (work/"protected.log.1").read_text()=="older\n"
    assert not list(work.glob(".hjp-*"))
print("log OK")
