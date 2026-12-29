"""Offline synthetic-repo tests of Windows task lifecycle (no media/HDMI access)."""
import argparse
import json
from pathlib import Path
import tempfile
import unittest
import windows_tasks as w


class Safety(unittest.TestCase):
    def test_identifiers(self):
        for invalid in ('../x','A','x/y','x.','con','lpt1','a'*49):
            with self.subTest(invalid=invalid),self.assertRaises(ValueError):w.task_name(invalid)
        self.assertEqual(w.task_name('dv-task'),'dv-task')
        for invalid in ('HEAD','br_dev_dv','main','feat/../foo','feat/A'):
            with self.subTest(invalid=invalid),self.assertRaises(ValueError):w.branch_name(invalid)
    def test_resource_budget(self):
        gib=1024**3
        self.assertEqual(w.job_budget(0,cpus=2,total_bytes=8*gib,available_bytes=7*gib),2)
        self.assertEqual(w.job_budget(8,cpus=2,total_bytes=8*gib,available_bytes=7*gib),2)
        self.assertEqual(w.job_budget(0,cpus=10,total_bytes=16*gib,available_bytes=2*gib),1)
        self.assertEqual(w.job_budget(0,cpus=32,total_bytes=8*gib,available_bytes=6*gib),2)
        self.assertEqual(w.job_budget(16,cpus=32,total_bytes=8*gib,available_bytes=6*gib),3)
        self.assertEqual(w.job_budget(0,cpus=16,total_bytes=16*gib,available_bytes=15*gib),2)
        with self.assertRaises(ValueError):w.job_budget(65,cpus=32,total_bytes=8*gib,available_bytes=6*gib)


class Lifecycle(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name).resolve()
        self.heads={}
        for n in w.REPOS:
            p=self.root/'src'/n;p.mkdir(parents=True)
            w._git(p,'init','-q','-b','br_dev_dv')
            w._git(p,'config','user.name','Synthetic QA')
            w._git(p,'config','user.email','qa@example.invalid')
            (p/'tracked.txt').write_text(n,encoding='utf-8')
            w._git(p,'add','tracked.txt');w._git(p,'commit','-qm','fixture')
            self.heads[n]=w.git(p,'rev-parse','HEAD')
        self.args=argparse.Namespace(name='task-test',repos='yuplayer',profile='qa',branch=None,delete_branch=True)
    def create(self):
        w.create(self.root,self.args,self.heads)
        return self.root/'worktrees/task-test/yuplayer'
    def test_baseline_and_full_gate(self):
        paths,heads,out=w.select(self.root,self.heads,None)
        self.assertEqual(heads,self.heads);self.assertEqual(out,self.root/'out/windows-x64/qa')
        self.assertEqual(paths['yuplayer'],self.root/'src/yuplayer')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,None,'full')
    def test_select_and_clean(self):
        dst=self.create();paths,heads,out=w.select(self.root,self.heads,'task-test')
        self.assertEqual(paths['yuplayer'],dst);self.assertEqual(paths['mpv'],self.root/'src/mpv')
        self.assertEqual(out,self.root/'out/windows-x64/qa/tasks/task-test')
        out.mkdir(parents=True);(out/'receipt.json').write_text('{}',encoding='utf-8')
        w.remove(self.root,self.args,self.heads)
        self.assertFalse(dst.exists());self.assertTrue((out/'receipt.json').is_file())
    def test_dirty_and_unmerged_retained(self):
        dst=self.create();(dst/'tracked.txt').write_text('dev edit',encoding='utf-8')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,'task-test')
        with self.assertRaises(ValueError):w.remove(self.root,self.args,self.heads)
        w._git(dst,'commit','-qam','dev commit')
        paths,heads,_=w.select(self.root,self.heads,'task-test')
        self.assertNotEqual(heads['yuplayer'],self.heads['yuplayer'])
        with self.assertRaises(ValueError):w.remove(self.root,self.args,self.heads)
        self.assertTrue(dst.exists())
    def test_shared_revision_advanced(self):
        self.create();p=self.root/'src/mpv';w._git(p,'commit','--allow-empty','-qm','baseline advanced')
        self.heads['mpv']=w.git(p,'rev-parse','HEAD')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,'task-test')
    def test_path_tamper(self):
        self.create();mf=self.root/'worktrees/task-test/workspace.json';data=json.loads(mf.read_text())
        data['overrides']['yuplayer']='../outside';mf.write_text(json.dumps(data))
        with self.assertRaises(ValueError):w.select(self.root,self.heads,'task-test')
    def test_civetweb_locked_wrapper_exact_bytes(self):
        mpv=self.root/'src/mpv';child=mpv/'subprojects/cinema-civetweb';child.mkdir(parents=True)
        w._git(child,'init','-q','-b','main');w._git(child,'config','user.name','Synthetic QA');w._git(child,'config','user.email','qa@example.invalid')
        (child/'source.c').write_text('pinned',encoding='utf-8');w._git(child,'add','source.c');w._git(child,'commit','-qm','civet source')
        sha=w.git(child,'rev-parse','HEAD');(mpv/'.gitignore').write_text('/subprojects/cinema-civetweb/\n',encoding='utf-8')
        (mpv/'subprojects/cinema-civetweb.wrap').write_text('[wrap-git]\ndirectory=cinema-civetweb\nurl=https://github.com/civetweb/civetweb.git\nrevision='+sha+'\npatch_directory=cinema-civetweb\n',encoding='utf-8')
        wrapper=mpv/'subprojects/packagefiles/cinema-civetweb/meson.build';wrapper.parent.mkdir(parents=True);wrapper.write_bytes(b'project(\'civet\')\n')
        w._git(mpv,'add','.gitignore','subprojects/cinema-civetweb.wrap','subprojects/packagefiles/cinema-civetweb/meson.build');w._git(mpv,'commit','-qm','pin wrap')
        self.heads['mpv']=w.git(mpv,'rev-parse','HEAD');generated=child/'meson.build';generated.write_bytes(wrapper.read_bytes())
        w.select(self.root,self.heads,None)
        generated.write_bytes(b'tampered\n')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,None)
        generated.unlink()
        with self.assertRaises(ValueError):w.select(self.root,self.heads,None)
        generated.write_bytes(wrapper.read_bytes());extra=child/'other.txt';extra.write_text('foreign',encoding='utf-8')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,None)
        extra.unlink();self.args.repos='mpv';w.create(self.root,self.args,self.heads)
        paths,_,_=w.select(self.root,self.heads,'task-test')
        task_wrapper=paths['mpv']/'subprojects/cinema-civetweb/meson.build'
        self.assertEqual(task_wrapper.read_bytes(),wrapper.read_bytes())
    def test_nested_checkout_and_preservation(self):
        base=self.root/'src/libbluray'; nested=base/'contrib/libudfread';nested.mkdir(parents=True)
        w._git(nested,'init','-q','-b','main')
        w._git(nested,'config','user.name','Synthetic QA')
        w._git(nested,'config','user.email','qa@example.invalid')
        (nested/'nested.txt').write_text('pinned',encoding='utf-8')
        w._git(nested,'add','nested.txt');w._git(nested,'commit','-qm','nested fixture')
        (base/'.gitmodules').write_text('[submodule "contrib/libudfread"]\n\tpath = contrib/libudfread\n\turl = ./unused\n',encoding='utf-8')
        w._git(base,'add','.gitmodules','contrib/libudfread');w._git(base,'commit','-qm','pin nested source')
        self.heads['libbluray']=w.git(base,'rev-parse','HEAD');self.args.repos='libbluray'
        w.create(self.root,self.args,self.heads)
        paths,_,_=w.select(self.root,self.heads,'task-test')
        copy=paths['libbluray']/'contrib/libudfread'
        self.assertEqual(w.git(copy,'rev-parse','HEAD'),w.git(nested,'rev-parse','HEAD'))
        with self.assertRaises(ValueError):w.remove(self.root,self.args,self.heads)
        self.assertTrue(copy.exists())
    def test_adopt_existing_worktree(self):
        base=self.root/'src/yuplayer';dst=self.root/'worktrees/legacy-ui'
        dst.parent.mkdir();w._git(base,'worktree','add','-b','build/task-test',dst)
        args=argparse.Namespace(name='task-test',repos='yuplayer=legacy-ui',branch='build/task-test',delete_branch=True)
        w.adopt(self.root,args,self.heads)
        paths,heads,out=w.select(self.root,self.heads,'task-test')
        self.assertEqual(paths['yuplayer'],dst);self.assertEqual(heads,self.heads)
        w.remove(self.root,args,self.heads)
        self.assertFalse(dst.exists())
    def test_hidden_index(self):
        p=self.root/'src/mpv';w._git(p,'update-index','--assume-unchanged','tracked.txt')
        with self.assertRaises(ValueError):w.select(self.root,self.heads,None)


if __name__=='__main__':unittest.main()
