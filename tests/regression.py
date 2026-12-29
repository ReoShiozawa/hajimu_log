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


def run(source):
    (work / "case.jp").write_text(source, encoding="utf-8")
    proc = subprocess.run([exe, "case.jp"], cwd=work, text=True,
                          capture_output=True, timeout=15)
    assert proc.returncode == 0, (proc.stdout, proc.stderr)
    return proc.stdout.splitlines()


with tempfile.TemporaryDirectory(dir=root) as folder:
    work = Path(folder)
    shutil.copy(root / (package + ".hjp"), work)
    assert run((root / "examples/quickstart.jp").read_text()) == ["真"]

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
