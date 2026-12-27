#!/usr/bin/env bash
# Kurulum uygulamasinin app.db ve config.txt mantigini PC'de dener.
# GitHub Actions'ta da calisir. Gerekenler: gcc, libsqlite3-dev, python3.
# Kullanim (depo kokunden): bash installer/test/ci_test.sh
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

gcc -O1 -Wall -o "$T/test_main" test_main.c ../src/db.c ../src/cfg.c -lsqlite3
fail=0
check() {   # check <ad> <beklenen metin> <komut...>
	local name=$1 want=$2; shift 2
	local out; out=$("$@" 2>&1 || true)
	if grep -qF -- "$want" <<<"$out"; then echo "ok    $name"
	else echo "FAIL  $name"; echo "      beklenen: $want"; sed 's/^/      | /' <<<"$out"; fail=1; fi
}

# --- titleId verme
python3 make_db.py "$T/a.db"
check "stats"            "folders=4 no_tid=2 nested=2 nested_no_tid=1 free=16" "$T/test_main" stats "$T/a.db"
check "titleId ver"      "r=0 changed=2"  "$T/test_main" fix "$T/a.db"
check "titleId tekrar"   "r=0 changed=0"  "$T/test_main" fix "$T/a.db"
check "titleId sonrasi"  "no_tid=0"       "$T/test_main" stats "$T/a.db"

# --- ic klasorleri cikarma + titleId temizleme
check "unnest"           "r=0 moved=2"    "$T/test_main" unnest "$T/a.db"
check "unnest sonrasi"   "nested=0"       "$T/test_main" stats "$T/a.db"
check "titleId temizle"  "r=0 cleared=4"  "$T/test_main" clear "$T/a.db"
check "temizlik sonrasi" "our_tid=0"      "$T/test_main" stats "$T/a.db"

# --- ic klasor varken temizleme reddedilmeli
python3 make_db.py "$T/b.db"
"$T/test_main" fix "$T/b.db" >/dev/null
check "temizle (ic klasor var)" "r=-1 cleared=0" "$T/test_main" clear "$T/b.db"

# --- ana menu dolu: unnest hicbir sey degistirmemeli
python3 make_db.py "$T/c.db" full
cp "$T/c.db" "$T/c0.db"
check "unnest (dolu menu)" "r=-2 moved=0" "$T/test_main" unnest "$T/c.db"
if cmp -s "$T/c.db" "$T/c0.db"; then echo "ok    dolu menu: dosya degismedi"; else echo "FAIL  dolu menu: dosya degisti"; fail=1; fi

# --- bozuk dizin (tema araclarinin biraktigi "missing from index")
python3 make_db.py "$T/i.db" badidx
# (SQLite surumune gore "missing from index X" ya da "wrong # of entries in index X")
check "bozuk dizin: eski hata"   "index idx_theme_time" "$T/test_main" fix "$T/i.db"
python3 make_db.py "$T/i2.db" badidx
python3 - "$T/i2.db" > "$T/before.txt" <<'PY'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
for t in ("tbl_appinfo_icon", "tbl_appinfo_page", "tbl_appinfo", "tbl_theme"):
    for r in db.execute("SELECT * FROM %s NOT INDEXED" % t): print(t, r)
PY
check "bozuk dizin: onarim"      "r=0 repaired=1 bad=0" "$T/test_main" repair "$T/i2.db"
check "bozuk dizin: tekrar"      "r=0 repaired=0 bad=0" "$T/test_main" repair "$T/i2.db"
python3 - "$T/i2.db" > "$T/after.txt" <<'PY'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
for t in ("tbl_appinfo_icon", "tbl_appinfo_page", "tbl_appinfo", "tbl_theme"):
    for r in db.execute("SELECT * FROM %s NOT INDEXED" % t): print(t, r)
PY
if cmp -s "$T/before.txt" "$T/after.txt" && [ -s "$T/before.txt" ]; then echo "ok    onarim tablolari degistirmedi"; else echo "FAIL  onarim tablolari degistirdi"; fail=1; fi
check "onarimdan sonra titleId"  "r=0 changed=2" "$T/test_main" fix "$T/i2.db"
python3 make_db.py "$T/d.db" dupidx
check "onarilamaz dizin"         "r=-1 repaired=0" "$T/test_main" repair "$T/d.db"
python3 make_db.py "$T/s.db"
cp "$T/s.db" "$T/s0.db"
check "saglam db: onarim yok"    "r=0 repaired=0 bad=0" "$T/test_main" repair "$T/s.db"
if cmp -s "$T/s.db" "$T/s0.db"; then echo "ok    saglam db: dosya degismedi"; else echo "FAIL  saglam db: dosya degisti"; fail=1; fi

# --- duzen karsilastirma
python3 make_db.py "$T/l1.db"
python3 make_db.py "$T/l2.db" full
check "duzen: eksik uygulama yok" "apps=4 missing=0"   "$T/test_main" missing "$T/l1.db" "$T/l2.db"
check "duzen: yeni uygulamalar"   "apps=20 missing=16" "$T/test_main" missing "$T/l2.db" "$T/l1.db"
echo bozuk > "$T/l3.db"
check "duzen: bozuk kayit"        "missing=-1"         "$T/test_main" missing "$T/l1.db" "$T/l3.db"

# --- geri yuklenen yedek sistemin su anki kart kimligini ve surumunu almali
python3 make_db.py "$T/b1.db"; python3 make_db.py "$T/b2.db"; python3 make_db.py "$T/b3.db"
q() { python3 -c "import sqlite3,sys;d=sqlite3.connect(sys.argv[1]);r=d.execute(sys.argv[2]).fetchall() if len(sys.argv)<4 else 0;d.commit();print(r)" "$@"; }
q "$T/b2.db" "UPDATE tbl_config SET val='KART-YENI' WHERE ikey=1" >/dev/null
q "$T/b2.db" "PRAGMA user_version=2000" >/dev/null
check "yedek uydur"              "r=0"            "$T/test_main" adopt "$T/b1.db" "$T/b2.db"
check "yedek: kart kimligi"      "[(1, 'KART-YENI'), (2, 7)]" q "$T/b1.db" "SELECT * FROM tbl_config ORDER BY ikey"
check "yedek: user_version"      "[(2000,)]"      q "$T/b1.db" "PRAGMA user_version"
q "$T/b2.db" "DELETE FROM tbl_config WHERE ikey=1" >/dev/null
check "yedek uydur: kartsiz"     "r=0"            "$T/test_main" adopt "$T/b3.db" "$T/b2.db"
check "yedek: kartsiz kimlik yok" "[(2, 7)]"      q "$T/b3.db" "SELECT * FROM tbl_config ORDER BY ikey"
check "yedek uydur: canli bozuk" "r=-1"           "$T/test_main" adopt "$T/b3.db" "$T/l3.db"

# --- 3. seviye
check "3. seviye yok"    "deep=0"         "$T/test_main" stats "$T/s.db"
python3 make_db.py "$T/deep.db" deep
check "3. seviye sayimi" "nested=3 nested_no_tid=1 free=16 our_tid=3 deep=1" "$T/test_main" stats "$T/deep.db"
check "3. seviye: hepsi cikar" "r=0 moved=3" "$T/test_main" unnest "$T/deep.db"
check "3. seviye: cikinca yok" "nested=0"    "$T/test_main" stats "$T/deep.db"

# --- kaldirinca ust klasorun simgesi
python3 test_icon.py "$T/test_main" "$T" || fail=1

# --- gecersiz dosya
echo "x" > "$T/bad.db"
check "gecersiz app.db"  "r=-1"           "$T/test_main" stats "$T/bad.db"

# --- config.txt
check "config ekle"      "<<END has=1 inmain=1" "$T/test_main" cfgadd c1.txt
check "config CRLF"      "<<END has=1 inmain=1" "$T/test_main" cfgadd c2.txt
check "config *main yok" "<<END has=1 inmain=1" "$T/test_main" cfgadd c3.txt
check "config benzer ad" "<<END has=1 inmain=1" "$T/test_main" cfgadd c4.txt
check "config sil"       "<<END has=0 inmain=0" "$T/test_main" cfgdel c2.txt
"$T/test_main" cfgadd c1.txt | sed -n '2,/<<END/p' | sed '$d' > "$T/c1b.txt"
"$T/test_main" cfgadd "$T/c1b.txt" | sed -n '2,/<<END/p' | sed '$d' > "$T/c1c.txt"
if cmp -s "$T/c1b.txt" "$T/c1c.txt"; then echo "ok    config tekrar ekleme degistirmiyor"; else echo "FAIL  config tekrar ekleme"; fail=1; fi

python3 regression.py "$T/test_main" || fail=1
gcc -O1 -Wall -Wextra -o "$T/replace" replace.c
"$T/replace" || fail=1
exit $fail
