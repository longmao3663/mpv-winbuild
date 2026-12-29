"""Persistent producer generation checks (no compiler subprocess)."""
import tempfile
import unittest
from pathlib import Path
import windows_incremental_producers as p

class Producers(unittest.TestCase):
    def setUp(self):
        t=tempfile.TemporaryDirectory();self.addCleanup(t.cleanup)
        self.root=Path(t.name).resolve()

    def test_cold_hot_reconfigure(self):
        g,ptr,r=p.generation(self.root,"a"*64,False)
        self.assertIsNone(r)
        (g/"payload").write_bytes(b"product")
        p.complete(g,ptr,"a"*64,evidence="built")
        old,_,receipt=p.generation(self.root,"a"*64,False)
        self.assertEqual(old,g)
        self.assertEqual(receipt["evidence"],"built")
        fresh,_,empty=p.generation(self.root,"a"*64,True)
        self.assertIsNone(empty)
        self.assertNotEqual(fresh,g)
        self.assertTrue((g/"payload").is_file())

    def test_changed_inventory_refused(self):
        g,ptr,_=p.generation(self.root,"b"*64,False)
        (g/"payload").write_bytes(b"x")
        p.complete(g,ptr,"b"*64)
        (g/"payload").write_bytes(b"y")
        with self.assertRaises(ValueError):
            p.generation(self.root,"b"*64,False)

    def test_interrupted_generation_refused(self):
        g,ptr,_=p.generation(self.root,"c"*64,False)
        (g/"payload").write_bytes(b"x")
        p.complete(g,ptr,"c"*64)
        (g/"producer.json").unlink()
        with self.assertRaises(OSError):
            p.generation(self.root,"c"*64,False)

class Snapshot(unittest.TestCase):
    def setUp(self):
        import json
        from windows_dependencies import PACKS, MANIFEST, sha, verify
        t=tempfile.TemporaryDirectory();self.addCleanup(t.cleanup)
        self.root=Path(t.name).resolve()
        self.deps=self.root/"deps";self.deps.mkdir()
        files={}
        for name in PACKS:
            pack=self.deps/name;pack.mkdir()
            f=pack/"dep";f.write_bytes(name.encode())
            files[f.relative_to(self.deps).as_posix()]=sha(f)
        (self.deps/MANIFEST).write_text(json.dumps({"schema":1,"packs":list(PACKS),"files":files}),encoding="utf-8")
        self.proof=verify(self.deps)
        self.tools=self.root/"tools";self.tools.mkdir()
        self.compiler=self.tools/"cc";self.compiler.write_bytes(b"compiler")
        self.roots={"tools":self.tools}
        self.files={"cc":self.compiler}
        self.env={"PATH":str(self.tools)}

    def observe(self):
        import sys
        from unittest.mock import patch
        from types import SimpleNamespace
        with patch.object(sys,"getwindowsversion",return_value=SimpleNamespace(build=26100),create=True):
            return p.snapshot(self.deps,self.proof,self.roots,self.files,self.env)

    def verify(self,identity):
        import sys
        from unittest.mock import patch
        from types import SimpleNamespace
        with patch.object(sys,"getwindowsversion",return_value=SimpleNamespace(build=26100),create=True):
            return p.verify_snapshot(self.deps,identity,self.roots,self.files,self.env)

    def test_env_stable_and_no_transient_tokens(self):
        a=p.producer_env({"PATH":str(self.tools),"TEMP":"job1","TOKEN":"secret1","PWD":"job1"},self.root)
        b=p.producer_env({"PATH":str(self.tools),"TEMP":"job2","TOKEN":"secret2","PWD":"job2"},self.root)
        self.assertEqual(a,b)
        self.assertNotIn("TOKEN",a)
        self.assertNotIn("PWD",a)
        self.assertEqual(a["TEMP"],str(self.root))

    def test_verified_deps_not_walked_twice_in_snapshot(self):
        from unittest.mock import patch
        with patch.object(p,"tree_digest",wraps=p.tree_digest) as observed:
            first=self.observe()
            self.assertEqual([call.args[0] for call in observed.call_args_list],[self.tools])
            self.assertTrue(self.verify(first))
            self.assertEqual([call.args[0] for call in observed.call_args_list],[self.tools,self.tools])

    def test_changed_tool_rejected(self):
        first=self.observe()
        self.compiler.write_bytes(b"new compiler")
        with self.assertRaises(ValueError):self.verify(first)

    def test_changed_dependency_rejected(self):
        first=self.observe()
        (self.deps/"ucrt64/dep").write_bytes(b"changed")
        with self.assertRaises(ValueError):self.verify(first)

    def test_nested_roots_dedup(self):
        sub=self.tools/"nested";sub.mkdir()
        result=p.roots_disjoint({"outer":self.tools,"inner":sub,"alias":self.tools})
        self.assertEqual(list(result.values()),[self.tools])

    def test_pending_state_and_import(self):
        g,pointer,_=p.generation(self.root,"d"*64,False)
        source=g/"prefix";source.mkdir();(source/"dll").write_bytes(b"src")
        p.begin_generation(g)
        p.complete(g,pointer,"d"*64)
        with self.assertRaises(ValueError):p.begin_generation(g)
        proof={"generation":str(g),"seal_sha256":p.sha(g/"producer.json")}
        result=p.import_prefix(source,self.root/"stage",proof,"libbluray")
        self.assertEqual(result["files"],1)
        p.finish_transaction({"libbluray":proof})
        p.begin_generation(g)
        (source/"dll").write_bytes(b"changed")
        with self.assertRaises(ValueError):p.import_prefix(source,self.root/"bad",proof,"libbluray")

if __name__=="__main__":unittest.main()
