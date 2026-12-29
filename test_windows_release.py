"""Synthetic qualification gate; never creates release authorization or real package."""
import json
from pathlib import Path
import tempfile
import unittest
from windows_release import EVIDENCE, qualify
from windows_sdk_contract import REPOSITORIES, digest, inventory

class ReleaseGate(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name).resolve()
        self.bundle=self.root/"bundle";self.sdk=self.root/"sdk";self.evidence=self.root/"evidence"
        for d in (self.bundle,self.sdk,self.evidence):d.mkdir()
        self.put(self.bundle/"YUPlayer.exe",b"fixture, not executable")
        self.put(self.sdk/"licenses/notice",b"fixture license")
        self.put(self.sdk/"bin/libmpv-2.dll",b"fixture, not executable")
        self.meta={"files":inventory(self.sdk),"platform":"windows-x64"}
        self.write(self.sdk/"manifest.json",self.meta)
        self.r={"schema":1,"kind":"yu-windows-full-release-qualification","platform":"windows-x64","profile":"full",
                "state":"passed","publishable":True,"sources":{n:"a"*40 for n in REPOSITORIES},
                "bundle_files":inventory(self.bundle),"sdk_files":inventory(self.sdk),
                "sdk_manifest_sha256":digest(self.sdk/"manifest.json"),"evidence":{}}
        for case in EVIDENCE:
            p=self.evidence/(case+".json")
            self.write(p,{"schema":1,"state":"passed","test":case,"sources":self.r["sources"],
                          "sdk_manifest_sha256":self.r["sdk_manifest_sha256"],"bundle_files":self.r["bundle_files"]})
            self.r["evidence"][case]={"status":"passed","sha256":digest(p)}
        self.receipt=self.root/"receipt.json";self.reseal()
    def put(self,p,b):p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(b)
    def write(self,p,v):self.put(p,json.dumps(v).encode())
    def reseal(self):self.write(self.receipt,self.r);self.pin=digest(self.receipt)
    def check(self):return qualify(self.bundle,self.sdk,self.receipt,self.pin,self.evidence)
    def test_fixture_gate(self):self.check() # NOT a real SDK; production delegation would reject.
    def test_qa_receipt(self):
        self.r["profile"]="qa";self.reseal()
        with self.assertRaises(ValueError):self.check()
    def test_qa_marker(self):
        self.put(self.bundle/"data/windows-dv/native-qa-sdk.json",b"marker")
        with self.assertRaises(ValueError):self.check()
    def test_altered_receipt(self):
        self.write(self.receipt,{**self.r,"publishable":False})
        with self.assertRaises(ValueError):self.check()
    def test_altered_sdk_notice(self):
        self.put(self.sdk/"licenses/notice",b"bad")
        with self.assertRaises(ValueError):self.check()
    def test_altered_bundle(self):
        self.put(self.bundle/"YUPlayer.exe",b"changed")
        with self.assertRaises(ValueError):self.check()
    def test_missing_evidence(self):
        del self.r["evidence"]["cold_start_clean_pc"];self.reseal()
        with self.assertRaises(ValueError):self.check()
    def test_wrong_rollback_receipt(self):
        p=self.evidence/"manual_upgrade_rollback.json";v=json.loads(p.read_text());v["bundle_files"]={};self.write(p,v)
        self.r["evidence"]["manual_upgrade_rollback"]["sha256"]=digest(p);self.reseal()
        with self.assertRaises(ValueError):self.check()
    def test_unreviewed_signed_cohort(self):
        self.r["evidence"]["signed_tvled_helper_cohort"]["status"]="pending";self.reseal()
        with self.assertRaises(ValueError):self.check()
if __name__=="__main__":unittest.main()
