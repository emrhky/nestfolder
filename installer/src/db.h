/*
 * app.db islemleri. Hepsi bir CALISMA KOPYASI uzerinde yapilir; canli
 * ur0:shell/db/app.db dosyasina yazma main.c'de, yeniden baslatmadan hemen
 * once yapilir. Platformdan bagimsiz (PC'de test edilir).
 */
#ifndef NEST_DB_H
#define NEST_DB_H

#define MAIN_PAGE_SLOTS 10   /* ana menu sayfasi basina ikon */

typedef void (*db_log_t)(const char *msg);

typedef struct {
	int folders;        /* tum klasorler */
	int no_tid;         /* titleId'si bos klasorler */
	int nested;         /* bir klasorun icindeki klasorler */
	int nested_no_tid;  /* bunlardan titleId'si bos olanlar (gorunmez) */
	int free_slots;     /* ana menudeki bos yerler */
	int our_tid;        /* eklentinin verdigi titleId'li klasorler (FLDRnnnnn) */
	int deep;           /* ic klasorun icindeki klasorler (3. seviye: acilmaz) */
	int bad_index;      /* onarilabilir bozuk dizin sayisi (baska hata varsa 0) */
} db_stats_t;

/* Kullanilacak SQLite VFS adi (NULL: varsayilan). Vita'da sceIo VFS'i. */
void db_set_vfs(const char *name);

/* Hata mesaji (son basarisiz cagri) */
const char *db_error(void);

int db_validate(const char *path);
int db_stats(const char *path, db_stats_t *st);

/* Ana ekrandaki uygulama sayisi (klasorler haric) ve a'da olup b'de olmayan
 * uygulamalar. <0: okunamadi */
int db_app_count(const char *path);
int db_missing_apps(const char *a, const char *b);

/* Geri yuklenecek yedege (path) canli app.db'nin user_version'ini ve hafiza
 * karti kimligini yaz; yoksa Shell acilista app.db'yi bastan kurar. 0: tamam */
int db_adopt_system(const char *path, const char *live);

/* Bozuk dizinleri (or. tema araclarinin biraktigi "rowid 16 missing from
 * index idx_theme_time") tablodaki verilerden yeniden kurar; tablolara
 * dokunmaz. Yalnizca integrity_check'in TUM hatalari dizin hatasiysa calisir.
 * *repaired: onarilan dizin sayisi. Sonuc ok degilse 0 kalir ve <0 doner;
 * bu durumda calisma kopyasi kullanilmamali (cagiran kopyayi tazeler). */
int db_repair_indexes(const char *path, int *repaired, db_log_t log);

/* titleId'si bos tum klasorlere FLDRnnnnn verir. *changed: verilen sayi.
 * Donus 0: basarili (integrity_check ok). */
int db_fix_titleids(const char *path, int *changed, db_log_t log);

/* Bir klasorun icindeki tum klasorleri ana menudeki bos yerlere tasir.
 * Yer yetmezse hicbir sey degistirmez ve -2 doner. */
int db_unnest_all(const char *path, int *moved, db_log_t log);

/* Eklentinin verdigi titleId'leri (klasor satirlarinda FLDR + 5 rakam)
 * temizler (NULL). Klasorler ic ice degilken cagrilmali (db_unnest_all'dan
 * sonra). *cleared: temizlenen sayi. */
int db_clear_titleids(const char *path, int *cleared, db_log_t log);

#endif
