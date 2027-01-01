import json,pathlib,subprocess,sys,tempfile
runtime=pathlib.Path(sys.argv[1]).resolve()
plugin=pathlib.Path(__file__).resolve().parents[1]/"hajimu_log.hjp"
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp);f=root/"audit.jp"
    trace="11"*16;span="22"*16;child="33"*16;other="44"*16
    f.write_text(f'''取り込む "{plugin}" として L
var h=L["open"]("ops.log","info")
L["set_context"](h,{{"token":"not-for-operation"}})
print(L["操作監査"](h,"{trace}","{span}","",5,"compile","success",12.5,"none"))
print(L["audit_operation"](h,"{trace}","{child}","{span}",5,"worker","rejected",4,"stale_generation"))
print(L["audit_operation"](h,"{other}","{child}","",6,"commit","success",1,"none"))
print(L["audit_operation"](h,"{trace}","{span}","{span}",5,"compile","success",0,"none"))
print(L["audit_operation"](h,"{trace}","{span}","",5,"compile","success",1,"free-text"))
print(L["audit_operation"](h,"{trace}","{span}","",5.5,"commit","success",1,"none"))
var rows=L["操作追跡"](h,"{trace}",10)
print(len(rows))
print(rows[0]["fields"]["kind"])
print(rows[1]["fields"]["diagnostic"])
var recent=L["query_operation"](h,"{trace}",1)
print(recent[0]["fields"]["span_id"])
L["set_redaction_paths"](h,[["span_id"]])
print(len(L["query_operation"](h,"{trace}",10)))
L["set_redaction_paths"](h,[])
print(len(L["query_operation"](h,"{trace}",10)))
print(L["close"](h))
''',encoding="utf8")
    p=subprocess.run([runtime,f],cwd=root,capture_output=True,text=True,check=True,timeout=20)
    assert not p.stderr,p
    assert p.stdout.splitlines()[:12]==["真","真","真","null","null","null","2","compile","stale_generation",child,"0","2"],p.stdout
    data=(root/"ops.log").read_text()
    assert "not-for-operation" not in data and "free-text" not in data
    rows=[json.loads(x) for x in data.splitlines()]
    assert len(rows)==3 and all(r["message"]=="operation_audit" and len(r["fields"])==8 for r in rows)
    assert rows[1]["fields"]["parent_span_id"]==span and rows[1]["fields"]["generation"]==5
print("PASS correlated operation audit, strict fields, trace filter, limit and secret-context exclusion")
