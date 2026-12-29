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

if __name__=="__main__":unittest.main()
