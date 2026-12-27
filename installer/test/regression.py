"""Run with python regression.py path/to/test_main. Only creates temporary fixtures."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sqlite3, subprocess, sys
from make_db import make, break_index

exe = Path(sys.argv[1]).resolve()
def run(op, expected, *args):
    output = subprocess.check_output([exe, op, *args]).decode("utf8")
    assert expected in output, (op, expected, output)

def sql(path, stmt):
    db = sqlite3.connect(path)
    try:
        result = db.execute(stmt).fetchall()
        db.commit()
        return result
    finally:
        db.close()

with TemporaryDirectory() as tmp:
    base = Path(tmp)
    p = base / 'layout.db'
    make(p, extra_nested=True)
    run('stats','nested=3 nested_no_tid=1 free=16 our_tid=3 deep=1',p)
    sql(p,"INSERT INTO tbl_appinfo VALUES('FLDR00002',1,'reserved')")
    run('fix','r=0 changed=2',p)
    assert not sql(p,"SELECT * FROM tbl_appinfo_icon WHERE titleId='FLDR00002'")
    run('fix','r=0 changed=0',p)
    run('clear','r=-1 cleared=0',p)
    apps = sql(p,"SELECT rowid,* FROM tbl_appinfo_icon WHERE icon0Type<>7 ORDER BY rowid")
    for i in range(40):
        sql(p,"UPDATE tbl_appinfo_icon SET title='%s' WHERE icon0Type=7" % ('界'*64 if i%2 else ''))
        run('fix','r=0 changed=0',p)
    run('unnest','r=0 moved=3',p)
    run('clear','r=0 cleared=5',p)
    run('stats','nested=0',p)
    assert apps == sql(p,"SELECT rowid,* FROM tbl_appinfo_icon WHERE icon0Type<>7 ORDER BY rowid")
    print('PASS legacy depth, ID collision, repeated duplicate/empty/Unicode titles, flatten, stock reload')
    for i, stmt in enumerate([
        "UPDATE tbl_appinfo_icon SET pageId=201,pos=4 WHERE title='Test A'",
        "UPDATE tbl_appinfo_icon SET reserved01=-11 WHERE title='Test B'",
        "UPDATE tbl_appinfo_icon SET pageId=999 WHERE title='Test B'",
        "UPDATE tbl_appinfo_icon SET titleId='FLDR00001' WHERE title='Test B'",
        "UPDATE tbl_appinfo_icon SET reserved01=-123 WHERE title='Test B'",
        "UPDATE tbl_appinfo_icon SET pos=10 WHERE title='Test B'",
        "UPDATE tbl_appinfo_icon SET reserved01='-12abc' WHERE title='Test B'",
        "CREATE TRIGGER fail BEFORE UPDATE ON tbl_appinfo_icon WHEN OLD.pageId=200 AND OLD.pos=2 BEGIN SELECT RAISE(ABORT,'injected'); END",
    ]):
        q = base / ('bad%d.db'%i)
        make(q)
        sql(q,stmt)
        original=q.read_bytes()
        run('unnest','r=-1 moved=0',q)
        assert original==q.read_bytes()
        run('fix','r=-1 changed=0',q)
        assert original==q.read_bytes()
    print('PASS 8 corrupt layouts or injected failures, both writes rejected byte-for-byte')
    q=base/'full.db'
    make(q,full_main=True)
    before=q.read_bytes()
    run('unnest','r=-2 moved=0',q)
    assert before==q.read_bytes()
    run('missing','apps=20 missing=16',q,p)
    run('missing','apps=4 missing=0',p,q)
    sql(q,"UPDATE tbl_config SET val='card2' WHERE ikey=1")
    sql(q,'PRAGMA user_version=2000')
    run('adopt','r=0',p,q)
    assert sql(p,'PRAGMA user_version')==[(2000,)]
    assert sql(p,'SELECT val FROM tbl_config WHERE ikey=1')==[('card2',)]
    for value in ("x'010002'", "123", "NULL"):
        sql(q,"UPDATE tbl_config SET val="+value+" WHERE ikey=1")
        run('adopt','r=0',p,q)
        assert sql(p,'SELECT typeof(val),val FROM tbl_config WHERE ikey=1')==sql(q,'SELECT typeof(val),val FROM tbl_config WHERE ikey=1')
    for i in range(2,80):
        sql(q,f"INSERT INTO tbl_appinfo_page(pageId,pageNo) VALUES({500+i},{i})")
    run('stats','free=780',q)
    run('unnest','r=0 moved=2',q)
    print('PASS binary, integer and NULL card IDs, 80 home pages')
    for kind, result in [('missing','r=0 repaired=1'),('dup','r=-1 repaired=0')]:
        q=base/(kind+'.db')
        make(q)
        break_index(q,kind)
        run('repair',result,q)
    print('PASS full layout, changed app sets, card/version adoption, damaged indexes')
    q=base/'deep.db'
    make(q)
    with sqlite3.connect(q) as db:
        for i in range(520):
            db.execute("INSERT INTO tbl_appinfo_page(pageId,pageNo) VALUES(?,?)",(204+i,-15-i))
            db.execute("INSERT INTO tbl_appinfo_icon(pageId,pos,type,icon0Type,reserved01) VALUES(?,0,5,7,?)",(203+i,-15-i))
    db.close()
    run('fix','r=0 changed=522',q)
    run('fix','r=0 changed=0',q)
    assert sql(q,'PRAGMA integrity_check')==[('ok',)]
    print('PASS 524 folder records including a 521-level chain')
    cfg=base/'config.txt'
    cfg.write_bytes(b'*main\r\nux0:tai/nestfolder.suprx\r\nur0:tai/nestfolder.suprx\r\n')
    run('cfgadd','has=1 inmain=0',cfg)
    run('cfgadd','<<END has=1 inmain=1',cfg)
    run('cfgdel','<<END has=0 inmain=0',cfg)
    print('PASS duplicate and alternate plugin paths')
