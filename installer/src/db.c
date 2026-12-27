#include "db.h"
#include "vsqlite.h"
#include "lang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* Mesajlar UTF-8 ve iki dilli (lang.h); fontu Turkce karakterleri cizer. */

#define FLDR_MAX 100000
#define TITLE_MAX 64



static char err_buf[256];
const char *db_error(void) { return err_buf; }

static const char *vfs_name;   /* NULL: SQLite varsayilani */
void db_set_vfs(const char *name) { vfs_name = name; }

static void set_err(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err_buf, sizeof(err_buf), fmt, ap);
	va_end(ap);
}

static void logf_(db_log_t log, const char *fmt, ...)
{
	if (!log) return;
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	log(buf);
}

/* UTF-8 karakter sinirinda kesen kopya */
static void copy_title(char *dst, const unsigned char *src)
{
	if (!src) { strcpy(dst, TR("(untitled)", "(adsız)")); return; }
	size_t n = strlen((const char *)src);
	if (n > TITLE_MAX - 1) {
		n = TITLE_MAX - 1;
		while (n > 0 && (src[n] & 0xC0) == 0x80) n--;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
	for (size_t i = 0; i < n; i++) if (dst[i] == '\n' || dst[i] == '\r') dst[i] = ' ';
}

static sqlite3 *db_open(const char *path)
{
	sqlite3 *db = NULL;
	err_buf[0] = 0;
	int rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, vfs_name);
	if (rc != SQLITE_OK) {
		set_err(TR("cannot open app.db (%d): %s", "app.db açılamadı (%d): %s"), db ? sqlite3_extended_errcode(db) : rc,
		        db ? sqlite3_errmsg(db) : "?");
		if (db) sqlite3_close(db);
		return NULL;
	}
	/* Gunluk ve gecici veriler bellekte: yan dosya acilmaz. Calisma kopyasi
	 * atilabilir oldugu icin dosya gunlugune gerek yok; ROLLBACK yine calisir. */
	sqlite3_exec(db, "PRAGMA journal_mode=MEMORY", NULL, NULL, NULL);
	sqlite3_exec(db, "PRAGMA temp_store=MEMORY", NULL, NULL, NULL);
	/* Vita app.db'si mi? */
	sqlite3_stmt *st;
	int ok = 0;
	if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND "
	                       "name IN ('tbl_appinfo_icon','tbl_appinfo_page')", -1, &st, NULL) == SQLITE_OK) {
		if (sqlite3_step(st) == SQLITE_ROW) ok = sqlite3_column_int(st, 0) == 2;
		sqlite3_finalize(st);
	}
	if (!ok) {
		set_err(TR("app.db does not contain the expected tables", "app.db beklenen tabloları içermiyor"));
		sqlite3_close(db);
		return NULL;
	}
	return db;
}

static int exec_sql(sqlite3 *db, const char *sql)
{
	if (sqlite3_exec(db, sql, NULL, NULL, NULL) != SQLITE_OK) {
		set_err(TR("SQL error (%s, %d): %s", "SQL hatası (%s, %d): %s"), sql, sqlite3_extended_errcode(db), sqlite3_errmsg(db));
		return -1;
	}
	return 0;
}

static int layout_ok(sqlite3 *db);
static int integrity_ok(sqlite3 *db)
{
	sqlite3_stmt *st;
	int ok = 0;
	if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("integrity_check failed to run: %s", "integrity_check çalışmadı: %s"), sqlite3_errmsg(db));
		return 0;
	}
	if (sqlite3_step(st) == SQLITE_ROW) {
		const unsigned char *t = sqlite3_column_text(st, 0);
		ok = t && strcmp((const char *)t, "ok") == 0;
		if (!ok) set_err("integrity_check: %s", t ? (const char *)t : "?");
	}
	sqlite3_finalize(st);
	return ok;
}

/* "... missing from index X" / "wrong # of entries in index X" -> X.
 * Baska her hata (sayfa, satir, benzersizlik) NULL: onarilmaz. */
static const char *bad_index_name(const char *msg)
{
	static const char *const pat[] = {" missing from index ", "wrong # of entries in index "};
	if (strncmp(msg, "row", 3) == 0) {
		const char *p = strstr(msg, pat[0]);
		if (p && !strchr(msg, '\n')) return p + strlen(pat[0]);
	}
	if (strncmp(msg, pat[1], strlen(pat[1])) == 0 && !strchr(msg, '\n')) return msg + strlen(pat[1]);
	return NULL;
}

#define MAX_BAD_IDX 16
#define IDX_NAME    96

/* 0: saglam; 1: yalnizca dizin hatalari (adlar names'te); -1: baska hata */
static int check_indexes(sqlite3 *db, char (*names)[IDX_NAME], int *n)
{
	sqlite3_stmt *st;
	int r = -1, rows = 0, rc;
	*n = 0;
	if (sqlite3_prepare_v2(db, "PRAGMA integrity_check(1000)", -1, &st, NULL) != SQLITE_OK) return -1;
	while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
		const char *t = (const char *)sqlite3_column_text(st, 0);
		if (!t) { r = -1; rows++; break; }
		if (rows++ == 0 && strcmp(t, "ok") == 0) { r = 0; break; }
		const char *name = bad_index_name(t);
		if (!name || !*name || strlen(name) >= IDX_NAME || strchr(name, '"')) { r = -1; break; }
		int k = 0;
		while (k < *n && strcmp(names[k], name) != 0) k++;
		if (k == *n) {
			if (*n == MAX_BAD_IDX) { r = -1; break; }
			strcpy(names[(*n)++], name);
		}
		r = 1;
	}
	if (rc != SQLITE_ROW && rc != SQLITE_DONE) r = -1;
	sqlite3_finalize(st);
	return rows ? r : -1;
}

int db_repair_indexes(const char *path, int *repaired, db_log_t log)
{
	char names[MAX_BAD_IDX][IDX_NAME];
	int n = 0, ret = -1;
	*repaired = 0;
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	int c = check_indexes(db, names, &n);
	if (c == 0) { ret = 0; goto out; }
	if (c < 0) { integrity_ok(db); goto out; }
	if (exec_sql(db,"BEGIN") < 0) goto out;   /* mesaji hazirla */
	for (int i = 0; i < n; i++) {
		char sql[IDX_NAME + 16];
		snprintf(sql, sizeof(sql), "REINDEX \"%.*s\"", IDX_NAME - 1, names[i]);
		if (exec_sql(db, sql) < 0) goto out;
		logf_(log, TR("  index %s rebuilt", "  %s dizini yeniden kuruldu"), names[i]);
	}
	if (!integrity_ok(db) || exec_sql(db,"COMMIT")<0) goto out;
	*repaired = n;
	ret = 0;
out:
	sqlite3_close(db);
	return ret;
}

static int query_int(sqlite3 *db, const char *sql, int *out)
{
	sqlite3_stmt *st;
	if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		return -1;
	}
	int rc = sqlite3_step(st);
	*out = rc == SQLITE_ROW ? sqlite3_column_int(st, 0) : 0;
	sqlite3_finalize(st);
	return rc == SQLITE_ROW ? 0 : -1;
}

#define FOLDER_PAGES "(SELECT pageId FROM tbl_appinfo_page WHERE pageNo < 0)"
#define NO_TID "(titleId IS NULL OR titleId = '')"

/* ===================================================================
 *  Ana menu sayfalari ve bos yerler
 * =================================================================== */
typedef struct { sqlite3_int64 pageId; int pageNo; unsigned used; } mpage_t;

static int load_main_pages(sqlite3 *db, mpage_t **out, int *npg)
{
	int cap;
	*out=NULL;
	if (query_int(db,"SELECT count(*) FROM tbl_appinfo_page WHERE pageNo>=0",&cap) ||
	    cap<0 || cap>2147483647/MAIN_PAGE_SLOTS) return -1;
	mpage_t *pg=calloc(cap ? cap : 1,sizeof(*pg));
	if (!pg) { set_err("Cannot allocate home page map"); return -1; }
	*out=pg;
	sqlite3_stmt *st, *st2;
	*npg = 0;
	if (sqlite3_prepare_v2(db, "SELECT pageId, pageNo FROM tbl_appinfo_page "
	                       "WHERE pageNo >= 0 ORDER BY pageNo", -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		return -1;
	}
	int rc;
	while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
		if (*npg == cap) break;
		pg[*npg].pageId = sqlite3_column_int64(st, 0);
		pg[*npg].pageNo = sqlite3_column_int(st, 1);
		pg[*npg].used = 0;
		(*npg)++;
	}
	sqlite3_finalize(st);
	if (rc != SQLITE_DONE || *npg != cap) { set_err("Incomplete home page scan"); return -1; }
	if (sqlite3_prepare_v2(db, "SELECT pos FROM tbl_appinfo_icon WHERE pageId = ?",
	                       -1, &st2, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		return -1;
	}
	for (int i = 0; i < *npg; i++) {
		sqlite3_reset(st2);
		if (sqlite3_bind_int64(st2, 1, pg[i].pageId) != SQLITE_OK) goto incomplete;
		while ((rc = sqlite3_step(st2)) == SQLITE_ROW) {
			int pos = sqlite3_column_int(st2, 0);
			/* Beklenmeyen pos: o sayfayi dolu say, dokunma */
			if (pos < 0 || pos >= MAIN_PAGE_SLOTS) pg[i].used = (1u << MAIN_PAGE_SLOTS) - 1;
			else pg[i].used |= 1u << pos;
		}
		if (rc != SQLITE_DONE) goto incomplete;
	}
	sqlite3_finalize(st2);
	return 0;
incomplete:
	sqlite3_finalize(st2); set_err("Incomplete slot scan"); return -1;
}

static int count_free(const mpage_t *pg, int npg)
{
	int n = 0;
	for (int i = 0; i < npg; i++)
		for (int p = 0; p < MAIN_PAGE_SLOTS; p++)
			if (!(pg[i].used & (1u << p))) n++;
	return n;
}

/* ===================================================================
 *  Durum
 * =================================================================== */
int db_stats(const char *path, db_stats_t *s)
{
	memset(s, 0, sizeof(*s));
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	int r = 0;
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7", &s->folders);
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7 AND " NO_TID, &s->no_tid);
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7 AND pageId IN "
	               FOLDER_PAGES, &s->nested);
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7 AND " NO_TID
	               " AND pageId IN " FOLDER_PAGES, &s->nested_no_tid);
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7 AND "
	               "titleId GLOB 'FLDR[0-9][0-9][0-9][0-9][0-9]'", &s->our_tid);
	r |= query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon c JOIN tbl_appinfo_page p ON p.pageId = c.pageId "
	               "WHERE c.icon0Type = 7 AND p.pageNo < 0 AND EXISTS (SELECT 1 FROM tbl_appinfo_icon f "
	               "WHERE f.icon0Type = 7 AND CAST(f.reserved01 AS INTEGER) = p.pageNo AND f.pageId IN "
	               FOLDER_PAGES ")", &s->deep);
	mpage_t *pg=NULL; int npg;
	if (r == 0 && load_main_pages(db, &pg, &npg) == 0) s->free_slots = count_free(pg, npg);
	else r = -1;
	free(pg);
	char names[MAX_BAD_IDX][IDX_NAME]; int nbad;
	s->bad_index = check_indexes(db, names, &nbad) == 1 ? nbad : 0;
	sqlite3_close(db);
	return r ? -1 : 0;
}

#define APPS "tbl_appinfo_icon WHERE icon0Type <> 7 AND titleId IS NOT NULL AND titleId <> ''"

int db_app_count(const char *path)
{
	int n = -1;
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	if (query_int(db, "SELECT COUNT(*) FROM " APPS, &n) < 0) n = -1;
	sqlite3_close(db);
	return n;
}

/* Geri yuklenecek yedegi sistemin su anki haline uydur. Shell acilista bunlari
 * karsilastirir; biri tutmazsa app.db'yi bastan kurar ve duzen kaybolur:
 *   user_version        bicim, dil ve bolge
 *   tbl_config ikey=1   en son kullanilan hafiza kartinin kimligi */
int db_adopt_system(const char *path, const char *live)
{
	sqlite3 *dl = db_open(live), *db = dl ? db_open(path) : NULL;
	sqlite3_stmt *st = NULL;
	sqlite3_stmt *card = NULL;
	char sql[64];
	int ver = 0, ret = -1, rc;
	if (!dl || !db) goto out;
	if (query_int(dl, "PRAGMA user_version", &ver) < 0) goto out;
	if (sqlite3_prepare_v2(dl, "SELECT val FROM tbl_config WHERE ikey = 1", -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(dl));
		goto out;
	}
	card = st;
	st = NULL;
	rc = sqlite3_step(card);
	if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
		set_err("Cannot read card identifier");
		goto out;
	}
	if (exec_sql(db, "BEGIN") < 0) goto out;
	snprintf(sql, sizeof(sql), "PRAGMA user_version = %d", ver);
	if (exec_sql(db, sql) < 0 || exec_sql(db, "DELETE FROM tbl_config WHERE ikey = 1") < 0) goto undo;
	if (rc == SQLITE_ROW) {
		if (sqlite3_prepare_v2(db, "INSERT INTO tbl_config(ikey, val) VALUES (1, ?)", -1, &st, NULL) != SQLITE_OK) goto undo;
		sqlite3_value *value = sqlite3_column_value(card,0);
		if (!value || sqlite3_bind_value(st,1,value)!=SQLITE_OK) {
			set_err("Cannot copy card identifier"); goto undo;
		}
		rc = sqlite3_step(st);
		sqlite3_finalize(st); st = NULL;
		if (rc != SQLITE_DONE) { set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db)); goto undo; }
	}
	if (!integrity_ok(db) || !layout_ok(db) || exec_sql(db, "COMMIT") < 0) goto undo;
	ret = 0;
	goto out;
undo:
	exec_sql(db, "ROLLBACK");
out:
	if (st) sqlite3_finalize(st);
	sqlite3_finalize(card);
	if (db) sqlite3_close(db);
	if (dl) sqlite3_close(dl);
	return ret;
}

int db_missing_apps(const char *a, const char *b)
{
	sqlite3 *da = db_open(a), *dbb = da ? db_open(b) : NULL;
	sqlite3_stmt *sa = NULL, *sb = NULL;
	int n = -1, rc = 0;
	if (!da || !dbb) goto out;
	if (sqlite3_prepare_v2(da, "SELECT DISTINCT titleId FROM " APPS, -1, &sa, NULL) != SQLITE_OK ||
	    sqlite3_prepare_v2(dbb, "SELECT 1 FROM tbl_appinfo_icon WHERE icon0Type<>7 AND titleId = ?", -1, &sb, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(sa ? dbb : da));
		goto out;
	}
	n = 0;
	while ((rc = sqlite3_step(sa)) == SQLITE_ROW) {
		sqlite3_reset(sb);
		const char *id=(const char *)sqlite3_column_text(sa,0);
		if (!id || sqlite3_bind_text(sb,1,id,-1,SQLITE_TRANSIENT)!=SQLITE_OK) { n=-1; break; }
		int r = sqlite3_step(sb);
		if (r == SQLITE_DONE) n++;
		else if (r != SQLITE_ROW) { n = -1; break; }
	}
	if (n >= 0 && rc != SQLITE_DONE) n = -1;
out:
	if (sa) sqlite3_finalize(sa);
	if (sb) sqlite3_finalize(sb);
	if (dbb) sqlite3_close(dbb);
	if (da) sqlite3_close(da);
	return n;
}

/* ===================================================================
 *  titleId verme
 * =================================================================== */
static void mark_fldr(unsigned char *used, const unsigned char *t)
{
	if (!t || strncmp((const char *)t, "FLDR", 4) != 0 || strlen((const char *)t) != 9) return;
	int v = 0;
	for (int k = 4; k < 9; k++) {
		if (t[k] < '0' || t[k] > '9') return;
		v = v * 10 + (t[k] - '0');
	}
	if (v > 0 && v < FLDR_MAX) used[v / 8] |= (unsigned char)(1u << (v % 8));
}

static int mark_from(sqlite3 *db, unsigned char *used, const char *sql)
{
	sqlite3_stmt *st;
	if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
	int rc;
	while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
		const unsigned char *id = sqlite3_column_text(st, 0);
		if (!id) break;
		mark_fldr(used, id);
	}
	sqlite3_finalize(st);
	return rc == SQLITE_DONE ? 0 : -1;
}

/* A negative page must have exactly one owner and reach a home page.
 * Walk parent links iteratively so the stack does not depend on depth. */
static int layout_ok(sqlite3 *db)
{
	int bad, n, rc, ok = 0;
	sqlite3_stmt *st = NULL;
	if (query_int(db,
	    "SELECT EXISTS(SELECT 1 FROM tbl_appinfo_icon i LEFT JOIN tbl_appinfo_page p ON p.pageId=i.pageId "
	    "WHERE p.pageId IS NULL OR typeof(i.pos)!='integer' OR i.pos NOT BETWEEN 0 AND 9 "
	    "OR (i.icon0Type=7 AND NOT EXISTS(SELECT 1 FROM tbl_appinfo_page c WHERE c.pageNo<0 "
	    "AND CAST(c.pageNo AS TEXT)=CAST(i.reserved01 AS TEXT)))) "
	    "OR EXISTS(SELECT 1 FROM tbl_appinfo_icon GROUP BY pageId,pos HAVING count(*)>1) "
	    "OR EXISTS(SELECT 1 FROM tbl_appinfo_icon WHERE titleId!='' GROUP BY titleId "
	    "HAVING count(*)>1 AND max(icon0Type=7)) "
	    "OR EXISTS(SELECT 1 FROM tbl_appinfo_page GROUP BY pageNo HAVING count(*)>1 "
	    "OR typeof(pageNo)!='integer' OR pageNo NOT BETWEEN -2147483648 AND 2147483646) "
	    "OR EXISTS(SELECT 1 FROM tbl_appinfo_icon WHERE icon0Type=7 GROUP BY CAST(reserved01 AS INTEGER) HAVING count(*)>1)",
	    &bad) || bad || query_int(db,"SELECT count(*) FROM tbl_appinfo_page WHERE pageNo<0",&n) || n<0)
		goto out;
	/* Sorted page numbers, one parent per row. Mark each edge at most twice. */
	typedef struct { int no, parent, state; } edge_t;
	edge_t *edges = calloc(n ? n : 1, sizeof(*edges));
	if (!edges) goto out;
	if (sqlite3_prepare_v2(db,"SELECT CAST(f.reserved01 AS INTEGER),p.pageNo "
	    "FROM tbl_appinfo_icon f JOIN tbl_appinfo_page p ON p.pageId=f.pageId "
	    "WHERE f.icon0Type=7 ORDER BY 1",-1,&st,NULL)!=SQLITE_OK) goto release;
	int count = 0;
	while ((rc=sqlite3_step(st))==SQLITE_ROW && count<n) {
		edges[count].no=sqlite3_column_int(st,0);
		edges[count++].parent=sqlite3_column_int(st,1);
	}
	if (rc!=SQLITE_DONE || count!=n) goto release;
	for (int i=0; i<n; i++) {
		int key=edges[i].parent, lo=0, hi=n;
		if (key>=0) { edges[i].parent=-1; continue; }
		while (lo<hi) {
			int mid=lo+(hi-lo)/2;
			if (edges[mid].no<key) lo=mid+1;
			else hi=mid;
		}
		if (lo==n || edges[lo].no!=key) goto release;
		edges[i].parent=lo;
	}
	for (int i=0; i<n; i++) {
		int j=i;
		while (j>=0 && !edges[j].state) {
			edges[j].state=1;
			j=edges[j].parent;
		}
		if (j>=0 && edges[j].state==1) goto release;
		for (j=i; j>=0 && edges[j].state==1; j=edges[j].parent) edges[j].state=2;
	}
	ok=1;
release:
	free(edges);
out:
	sqlite3_finalize(st);
	if (!ok) set_err("Invalid or unreadable LiveArea layout (page, slot, folder link or ID)");
	return ok;
}

int db_validate(const char *path)
{
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	int ok = integrity_ok(db) && layout_ok(db);
	sqlite3_close(db);
	return ok ? 0 : -1;
}

typedef struct { sqlite3_int64 rowid, pageId; int nested, pos; char title[TITLE_MAX]; } row_t;

int db_fix_titleids(const char *path, int *changed, db_log_t log)
{
	*changed = 0;
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	unsigned char *used = calloc(FLDR_MAX / 8 + 1, 1);
	int capacity = 0;
	row_t *rows = NULL;
	if (layout_ok(db) && !query_int(db,"SELECT count(*) FROM tbl_appinfo_icon WHERE icon0Type=7",&capacity) && capacity>=0)
		rows = calloc(capacity ? capacity : 1, sizeof(row_t));

	int n = 0, ret = -1;
	sqlite3_stmt *st = NULL;
	if (!used || !rows) { if (!err_buf[0]) set_err(TR("out of memory", "bellek yetersiz")); goto out; }

	int metadata;
	if (query_int(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name='tbl_appinfo'", &metadata) ||
	    mark_from(db, used, "SELECT titleId FROM tbl_appinfo_icon WHERE titleId LIKE 'FLDR%'") ||
	    (metadata && mark_from(db, used, "SELECT titleId FROM tbl_appinfo WHERE titleId LIKE 'FLDR%'"))) {
		set_err("Incomplete titleId scan"); goto out;
	}

	if (sqlite3_prepare_v2(db, "SELECT rowid, title, pageId, pageId IN " FOLDER_PAGES
	                       " FROM tbl_appinfo_icon WHERE icon0Type = 7 AND " NO_TID
	                       " ORDER BY pageId, pos", -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		goto out;
	}
	int rc;
	while ((rc = sqlite3_step(st)) == SQLITE_ROW && n < capacity) {
		rows[n].rowid = sqlite3_column_int64(st, 0);
		copy_title(rows[n].title, sqlite3_column_text(st, 1));
		rows[n].pageId = sqlite3_column_int64(st, 2);
		rows[n].nested = sqlite3_column_int(st, 3);
		n++;
	}
	sqlite3_finalize(st); st = NULL;
	if (rc != SQLITE_DONE) { set_err("Incomplete folder scan"); goto out; }
	if (n == 0) { ret = 0; goto out; }

	if (exec_sql(db, "BEGIN") < 0) goto out;
	if (sqlite3_prepare_v2(db, "UPDATE tbl_appinfo_icon SET titleId = ? WHERE rowid = ?",
	                       -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		exec_sql(db, "ROLLBACK");
		goto out;
	}
	int next = 1;
	for (int i = 0; i < n; i++) {
		while (next < FLDR_MAX && (used[next / 8] & (1u << (next % 8)))) next++;
		if (next >= FLDR_MAX) { set_err(TR("no free FLDR number left", "boş FLDR numarası kalmadı")); break; }
		char tid[16];
		snprintf(tid, sizeof(tid), "FLDR%05d", next % FLDR_MAX);
		used[next / 8] |= (unsigned char)(1u << (next % 8));
		sqlite3_reset(st);
		if (sqlite3_bind_text(st, 1, tid, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
		    sqlite3_bind_int64(st, 2, rows[i].rowid) != SQLITE_OK ||
		    sqlite3_step(st) != SQLITE_DONE || sqlite3_changes(db) != 1) {
			set_err(TR("cannot write titleId (%d): %s", "titleId yazılamadı (%d): %s"), sqlite3_extended_errcode(db), sqlite3_errmsg(db));
			break;
		}
		logf_(log, "  %s → %s%s", rows[i].title, tid,
		      rows[i].nested ? TR("  (inside a folder, will be visible again)", "  (klasör içinde, yeniden görünecek)") : "");
		(*changed)++;
	}
	sqlite3_finalize(st); st = NULL;
	if (*changed != n) { exec_sql(db, "ROLLBACK"); *changed = 0; goto out; }
	if (!integrity_ok(db) || !layout_ok(db) || exec_sql(db, "COMMIT") < 0) { exec_sql(db, "ROLLBACK"); *changed = 0; goto out; }
	ret = 0;
out:
	if (st) sqlite3_finalize(st);
	free(used);
	free(rows);
	sqlite3_close(db);
	return ret;
}

/* ===================================================================
 *  Ic klasorleri ana menuye cikarma
 * =================================================================== */

/* Klasor sayfasinin (pageId) sahibi olan klasor satirinin pageId'si.
 * Klasor satirinin reserved01 degeri icerik sayfasinin pageNo'sudur. */
static int owner_page(sqlite3 *db, sqlite3_int64 page, sqlite3_int64 *owner)
{
	sqlite3_stmt *st;
	int ok = 0;
	if (sqlite3_prepare_v2(db, "SELECT f.pageId FROM tbl_appinfo_icon f, tbl_appinfo_page p "
	                       "WHERE p.pageId = ? AND f.icon0Type = 7 AND "
	                       "CAST(f.reserved01 AS INTEGER) = p.pageNo LIMIT 1",
	                       -1, &st, NULL) != SQLITE_OK) return 0;
	sqlite3_bind_int64(st, 1, page);
	if (sqlite3_step(st) == SQLITE_ROW) { *owner = sqlite3_column_int64(st, 0); ok = 1; }
	sqlite3_finalize(st);
	return ok;
}

/* ===================================================================
 *  Ust klasorun simgesinden cikan ic klasoru silme
 *
 *  Shell klasor simgesini hazir resim olarak reserved05'te tutar: DDS, DXT5,
 *  128x128. Icerik Shell disinda degisince resmi yeniden cizmez; cikarilan ic
 *  klasor simgede kalir. Resimde 10 yuva var, 32x32 (3-4-3); yuvalar arasinda
 *  ortak 4x4 blok olmadigindan bir yuva komsusuna dokunmadan silinebilir.
 *  Resim bu yerlesime uymuyorsa oldugu gibi birakilir.
 * =================================================================== */
#define IC_BLOCKS 32                 /* 128 / 4 */
#define IC_HEAD   128                /* "DDS " + baslik */
#define IC_SIZE   (IC_HEAD + IC_BLOCKS * IC_BLOCKS * 16)

static int ic_slot(int bx, int by)
{
	static const signed char three[4] = {2, 12, 22, 0}, four[4] = {-3, 7, 17, 27};
	int row = by >= 3 && by < 12 ? 0 : by >= 12 && by < 20 ? 1 : by >= 20 && by < 29 ? 2 : -1;
	if (row < 0) return -1;
	for (int i = 0; i < (row == 1 ? 4 : 3); i++) {
		int x0 = row == 1 ? four[i] : three[i];
		if (bx >= x0 && bx < x0 + 8) return row == 0 ? i : row == 1 ? 3 + i : 7 + i;
	}
	return -1;
}

/* DXT5 blogunda gorunen piksel var mi? */
static int ic_visible(const unsigned char *b)
{
	int a[8] = {b[0], b[1]};
	unsigned long long bits = 0;
	for (int i = 0; i < 6; i++) bits |= (unsigned long long)b[2 + i] << (8 * i);
	if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[1 + i] = ((7 - i) * a[0] + i * a[1]) / 7;
	else { for (int i = 1; i < 5; i++) a[1 + i] = ((5 - i) * a[0] + i * a[1]) / 5; a[6] = 0; a[7] = 255; }
	for (int i = 0; i < 16; i++) if (a[(bits >> (3 * i)) & 7] > 24) return 1;
	return 0;
}

/* before: tasimadan onceki dolu yuvalar, gone: bosalanlar (bit maskesi).
 * 1: img degisti */
static int ic_erase(unsigned char *img, int len, unsigned before, unsigned gone)
{
	static const unsigned char head[] = {'D', 'D', 'S', ' ', 124, 0, 0, 0};
	unsigned seen = 0;
	if (!gone || len < IC_SIZE || memcmp(img, head, sizeof(head)) != 0 || memcmp(img + 84, "DXT5", 4) != 0 ||
	    img[12] != 128 || img[13] || img[14] || img[15] || img[16] != 128 || img[17] || img[18] || img[19]) return 0;
	for (int i = 0; i < IC_BLOCKS * IC_BLOCKS; i++) {
		int s = ic_slot(i % IC_BLOCKS, i / IC_BLOCKS);
		if (!ic_visible(img + IC_HEAD + i * 16)) continue;
		if (s < 0) return 0;         /* yuvalarin disinda resim: beklenen yerlesim degil */
		seen |= 1u << s;
	}
	if (seen != before) return 0;    /* resim klasorun icerigiyle ortusmuyor */
	for (int i = 0; i < IC_BLOCKS * IC_BLOCKS; i++) {
		int s = ic_slot(i % IC_BLOCKS, i / IC_BLOCKS);
		if (s >= 0 && (gone >> s) & 1u) memset(img + IC_HEAD + i * 16, 0, 16);
	}
	return 1;
}

/* page: ic klasorlerin ciktigi klasor sayfasi. Yalnizca gorunus: hata olursa
 * simge eski halinde kalir, islem surer. */
static void fix_folder_image(sqlite3 *db, sqlite3_int64 page, unsigned gone)
{
	sqlite3_stmt *st = NULL;
	unsigned char *img = NULL;
	sqlite3_int64 rowid = 0;
	unsigned left = 0;
	int len = 0;
	if (sqlite3_prepare_v2(db, "SELECT pos FROM tbl_appinfo_icon WHERE pageId = ?", -1, &st, NULL) != SQLITE_OK) return;
	sqlite3_bind_int64(st, 1, page);
	while (sqlite3_step(st) == SQLITE_ROW) {
		int p = sqlite3_column_int(st, 0);
		if (p >= 0 && p < 10) left |= 1u << p;
	}
	sqlite3_finalize(st); st = NULL;
	if (sqlite3_prepare_v2(db, "SELECT f.rowid, f.reserved05 FROM tbl_appinfo_icon f, tbl_appinfo_page p "
	                       "WHERE p.pageId = ? AND f.icon0Type = 7 AND "
	                       "CAST(f.reserved01 AS INTEGER) = p.pageNo LIMIT 1", -1, &st, NULL) != SQLITE_OK) return;
	sqlite3_bind_int64(st, 1, page);
	if (sqlite3_step(st) == SQLITE_ROW) {
		const void *b = sqlite3_column_blob(st, 1);
		rowid = sqlite3_column_int64(st, 0);
		len = sqlite3_column_bytes(st, 1);
		if (b && len >= IC_SIZE && len <= IC_SIZE + 4096 && (img = malloc((size_t)len)) != NULL) memcpy(img, b, (size_t)len);
	}
	sqlite3_finalize(st); st = NULL;
	if (img && ic_erase(img, len, left | gone, gone) &&
	    sqlite3_prepare_v2(db, "UPDATE tbl_appinfo_icon SET reserved05 = ? WHERE rowid = ?", -1, &st, NULL) == SQLITE_OK) {
		if (sqlite3_bind_blob(st, 1, img, len, SQLITE_TRANSIENT)==SQLITE_OK &&
		    sqlite3_bind_int64(st, 2, rowid)==SQLITE_OK) sqlite3_step(st);
		sqlite3_finalize(st);
	}
	free(img);
}

int db_unnest_all(const char *path, int *moved, db_log_t log)
{
	*moved = 0;
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	int capacity = 0;
	row_t *rows = NULL;
	if (layout_ok(db) && !query_int(db,"SELECT count(*) FROM tbl_appinfo_icon WHERE icon0Type=7",&capacity) && capacity>=0)
		rows = calloc(capacity ? capacity : 1, sizeof(row_t));

	mpage_t *pg=NULL; int npg = 0;
	sqlite3_stmt *st = NULL;
	int n = 0, ret = -1;
	if (!rows) { if (!err_buf[0]) set_err(TR("out of memory", "bellek yetersiz")); goto out; }

	if (sqlite3_prepare_v2(db, "SELECT rowid, title, pageId, pos FROM tbl_appinfo_icon "
	                       "WHERE icon0Type = 7 AND pageId IN " FOLDER_PAGES
	                       " ORDER BY pageId, pos", -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		goto out;
	}
	int rc;
	while ((rc = sqlite3_step(st)) == SQLITE_ROW && n < capacity) {
		rows[n].rowid = sqlite3_column_int64(st, 0);
		copy_title(rows[n].title, sqlite3_column_text(st, 1));
		rows[n].pageId = sqlite3_column_int64(st, 2);
		rows[n].pos = sqlite3_column_int(st, 3);
		n++;
	}
	sqlite3_finalize(st); st = NULL;
	if (rc != SQLITE_DONE) { set_err("Incomplete folder scan"); goto out; }
	if (n == 0) { ret = 0; goto out; }

	if (load_main_pages(db, &pg, &npg) < 0) goto out;
	if (npg == 0) { set_err(TR("no home screen page found", "ana menü sayfası bulunamadı")); goto out; }
	int nfree = count_free(pg, npg);
	if (nfree < n) {
		set_err(TR("%d free home screen slots needed, %d available. Put a few "
		           "icons into a folder first.",
		           "Ana menüde %d boş yer gerekli, %d var. Önce ana menüden "
		           "birkaç ikonu bir klasöre koy."), n, nfree);
		ret = -2;
		goto out;
	}

	if (exec_sql(db, "BEGIN") < 0) goto out;
	if (sqlite3_prepare_v2(db, "UPDATE tbl_appinfo_icon SET pageId = ?, pos = ? WHERE rowid = ?",
	                       -1, &st, NULL) != SQLITE_OK) {
		set_err(TR("SQL error: %s", "SQL hatası: %s"), sqlite3_errmsg(db));
		exec_sql(db, "ROLLBACK");
		goto out;
	}
	for (int i = 0; i < n; i++) {
		/* Ust klasorun bulundugu ana sayfadan basla */
		int start = 0;
		sqlite3_int64 page = rows[i].pageId, up;
		for (int d = 0; d < capacity && owner_page(db, page, &up); d++) {
			page = up;
			int found = -1;
			for (int k = 0; k < npg; k++) if (pg[k].pageId == page) { found = k; break; }
			if (found >= 0) { start = found; break; }
		}
		int tp = -1, tpos = -1;
		for (int k = 0; k < npg && tp < 0; k++) {
			int pi = (start + k) % npg;
			for (int p = 0; p < MAIN_PAGE_SLOTS; p++)
				if (!(pg[pi].used & (1u << p))) { tp = pi; tpos = p; break; }
		}
		if (tp < 0) { set_err(TR("no free slot found", "boş yer bulunamadı")); break; }
		sqlite3_reset(st);
		if (sqlite3_bind_int64(st, 1, pg[tp].pageId) != SQLITE_OK ||
		    sqlite3_bind_int(st, 2, tpos) != SQLITE_OK ||
		    sqlite3_bind_int64(st, 3, rows[i].rowid) != SQLITE_OK ||
		    sqlite3_step(st) != SQLITE_DONE || sqlite3_changes(db) != 1) {
			set_err(TR("cannot move folder (%d): %s", "klasör taşınamadı (%d): %s"), sqlite3_extended_errcode(db), sqlite3_errmsg(db));
			break;
		}
		pg[tp].used |= 1u << tpos;
		logf_(log, TR("  %s → home screen, page %d", "  %s → ana menü, sayfa %d"), rows[i].title, pg[tp].pageNo + 1);
		(*moved)++;
	}
	sqlite3_finalize(st); st = NULL;
	if (*moved != n) { exec_sql(db, "ROLLBACK"); *moved = 0; goto out; }
	/* satirlar pageId sirali: her ust klasor bir kez */
	for (int i = 0; i < n; ) {
		sqlite3_int64 page = rows[i].pageId;
		unsigned gone = 0;
		for (; i < n && rows[i].pageId == page; i++)
			if (rows[i].pos >= 0 && rows[i].pos < 10) gone |= 1u << rows[i].pos;
		fix_folder_image(db, page, gone);
	}
	if (!integrity_ok(db) || !layout_ok(db) || exec_sql(db, "COMMIT") < 0) { exec_sql(db, "ROLLBACK"); *moved = 0; goto out; }
	ret = 0;
out:
	if (st) sqlite3_finalize(st);
	free(pg);
	free(rows);
	sqlite3_close(db);
	return ret;
}

/* ===================================================================
 *  Kaldirirken titleId'leri temizleme
 * =================================================================== */
#define OUR_TID "(icon0Type = 7 AND titleId GLOB 'FLDR[0-9][0-9][0-9][0-9][0-9]')"

int db_clear_titleids(const char *path, int *cleared, db_log_t log)
{
	*cleared = 0;
	sqlite3 *db = db_open(path);
	if (!db) return -1;
	int ret = -1, n = 0, nested = 0;
	if (query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE " OUR_TID, &n) < 0) goto out;
	if (n == 0) { ret = 0; goto out; }
	/* Guvenlik: hala ic ice klasor varsa titleId'siz kalip gorunmez olurlar */
	if (query_int(db, "SELECT COUNT(*) FROM tbl_appinfo_icon WHERE icon0Type = 7 AND pageId IN "
	              FOLDER_PAGES, &nested) < 0) goto out;
	if (nested) {
		set_err(TR("%d nested folder(s) still inside a folder; titleIds not cleared",
		           "%d klasör hâlâ bir klasörün içinde; titleId'ler temizlenmedi"), nested);
		goto out;
	}
	if (exec_sql(db, "BEGIN") < 0) goto out;
	if (exec_sql(db, "UPDATE tbl_appinfo_icon SET titleId = NULL WHERE " OUR_TID) < 0) {
		exec_sql(db, "ROLLBACK");
		goto out;
	}
	*cleared = sqlite3_changes(db);
	if (*cleared != n) {
		set_err(TR("expected %d titleIds, cleared %d", "%d titleId bekleniyordu, %d temizlendi"), n, *cleared);
		exec_sql(db, "ROLLBACK");
		*cleared = 0;
		goto out;
	}
	if (!integrity_ok(db) || !layout_ok(db) || exec_sql(db, "COMMIT") < 0) { exec_sql(db, "ROLLBACK"); *cleared = 0; goto out; }
	(void)log;
	ret = 0;
out:
	sqlite3_close(db);
	return ret;
}
