import ctypes as C
import json
from pathlib import Path
import sys

class Context(C.Structure):
    _fields_=[("last_topic",C.c_int),("turns",C.c_uint32)]
class Reply(C.Structure):
    _fields_=[("topic",C.c_int),("topic_name",C.c_char_p),("text",C.c_char_p),("speech",C.c_char_p),("source",C.c_char_p),("matched",C.c_bool),("online_candidate",C.c_bool)]
lib=C.CDLL(sys.argv[1])
lib.k10_faq_init.argtypes=[C.POINTER(Context)]
lib.k10_faq_answer.argtypes=[C.POINTER(Context),C.c_char_p,C.POINTER(Reply)]
cases=json.loads((Path(__file__).parent/"cases.json").read_text())
if len(sys.argv)>2:cases+=json.loads(Path(sys.argv[2]).read_text())
failures=[]
for case in cases:
    ctx=Context();lib.k10_faq_init(C.byref(ctx));reply=Reply()
    lib.k10_faq_answer(C.byref(ctx),case["question"].encode(),C.byref(reply))
    actual=reply.topic_name.decode()
    if actual!=case["expected"]:failures.append({**case,"actual":actual})
    assert reply.text and reply.speech
    if reply.matched and actual not in ["greeting","thanks"]:assert reply.source
    assert not reply.online_candidate or actual=="unknown"
ctx=Context();lib.k10_faq_init(C.byref(ctx));first=Reply();second=Reply()
lib.k10_faq_answer(C.byref(ctx),"你有多少内存".encode(),C.byref(first))
lib.k10_faq_answer(C.byref(ctx),"再说一遍".encode(),C.byref(second))
assert first.topic==second.topic and first.speech!=second.speech
lib.k10_faq_answer(C.byref(ctx),"今天的天气".encode(),C.byref(second))
lib.k10_faq_answer(C.byref(ctx),"那这个呢".encode(),C.byref(second));assert second.topic_name==b"unknown"
for raw in [None,b"x"*512,b"x"*4096,b" ",b"\xff\xfe"]:
    reply=Reply();lib.k10_faq_answer(None,raw,C.byref(reply));assert reply.topic_name==b"unknown"
lib.k10_faq_answer(None,b"hello",None)
for n in range(512):
    reply=Reply();lib.k10_faq_answer(None,("?"*n).encode(),C.byref(reply));assert reply.topic_name==b"unknown"
print(json.dumps({"cases":len(cases),"semantic_failures":failures,"boundary_checks":520},ensure_ascii=False,indent=2))
if failures:raise SystemExit(1)
