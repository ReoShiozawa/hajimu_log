import json
from pathlib import Path
import subprocess
import sys
import tempfile

runtime=Path(sys.argv[1]).resolve()
plugin=Path(__file__).resolve().parents[1]/"hajimu_log.hjp"
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);script=root/"job.jp"
    ident="1a"*16; fp="9b"*32
    script.write_text(f'''取り込む "{plugin}" として L
var audit_log = L["open"]("jobs.log","info")
L["set_context"](audit_log,{{"private":"not-for-audit","token":"not-for-audit"}})
print(L["ジョブ監査"](audit_log,"import","success","{ident}","{fp}",12.75,"none"))
print(L["audit_job"](audit_log,"solve","cancelled","{ident}","",100,"timeout"))
print(L["audit_job"](audit_log,"render","failed","{ident}","",12,"internal"))
print(L["audit_job"](audit_log,"arbitrary","success","{ident}","",2,"none"))
print(L["audit_job"](audit_log,"save","success","token-is-not-an-id","",2,"none"))
print(L["audit_job"](audit_log,"save","success","{ident}","file:///etc/passwd",2,"none"))
print(L["audit_job"](audit_log,"save","success","{ident}","",2,"arbitrary-secret"))
print(L["audit_job"](audit_log,"save","success","{ident}","",-2,"none"))
L["close"](audit_log)
''',encoding="utf8")
    r=subprocess.run([runtime,script],cwd=root,capture_output=True,text=True,check=True,timeout=20)
    assert not r.stderr and r.stdout.splitlines()==["真"]*3+["null"]*5,r
    raw=(root/"jobs.log").read_text(encoding="utf8")
    assert "not-for-audit" not in raw and "token" not in raw and "secret" not in raw and "/etc/passwd" not in raw
    lines=[json.loads(x) for x in raw.splitlines()]
    assert [l["level"].lower() for l in lines]==["info","warn","error"] and [l["message"] for l in lines]==["job_audit"]*3,lines
    assert lines[0]["fields"]=={"job_id":ident,"kind":"import","status":"success","fingerprint":fp,"elapsed_ms":12.75,"diagnostic":"none"}
print("PASS structured job audit, fixed codes, secret-context exclusion and invalid input rejection")
