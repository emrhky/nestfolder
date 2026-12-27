/*
 * nestfolder 1.1.2 - PS Vita (bilinen 3.60+ SceShell duzenleri) LiveArea ic ice klasor eklentisi
 *
 * Ozet:
 *  - Klasor icinde klasor acma (en fazla 2 seviye). Ic klasor acilirken
 *    Shell ust klasoru kapatip ogeleri yok ettigi icin, Shell'e ogenin
 *    eklentiye ait bir kopyasi verilir. Kopya GERCEK kaydi (+0x34) gosterir;
 *    kaydin referans sayaci (+0x38 kontrol blogu, sayac +4) bir artirilir.
 *    Her kopyanin kendi taklit kabi (+0x14) var; kabin +0x1c fonksiyonu
 *    acilistan once gercek kaptan alinan sayfa kimligini dondurur
 *    (ad degistirme kaydi SetIconInfoJob bunu kullanir).
 *    Kopyanin ad alani (+0x04, paf::wstring {ptr,len}) gercek ogenin metin
 *    bellegini gosteriyordu; gercek oge yok edilince bu bellek serbest
 *    kaliyor, ad degistirme Shell wstring atamasindan once ayni bellegi
 *    ikinci kez serbest birakiyordu (ara sira kilitlenme). 2.27: kopya,
 *    adin kendi kopyasini tasir.
 *  - Geri (O) ust klasore doner.
 *  - Birakma kontrolu ("oge klasor mu?"): ana menude her sey serbest
 *    (titleId'si bos klasor ve icinde klasor olan klasor haric: ikincisi
 *    acilamayan bir 3. seviye olustururdu); bir klasorun icindeyken alt
 *    klasore uygulama birakilabilir, klasor birakilamaz.
 *  - Klasor olusturulurken titleId atanir. Kullanilan FLDR numaralari
 *    acilista app.db ham taranarak bulunur.
 *  - Klasor listesine titleId'si bos oge eklenmesi engellenir.
 *  - Klasor ikonu kucuk resmi (ReloadFolderIconCaptureJob):
 *    is, klasorun icindekileri app.db'den (SceLsdb) okuyup resmi ciziyor ve
 *    satirin reserved05 alanina yaziyor. Shell klasor icerigini app.db'ye
 *    klasor KAPANIRKEN yaziyor; klasor listesi kancasi (FL_ADD) sadece
 *    bellekteki listeyi degistiriyor. Bu yuzden ic klasor icin cizim, Shell
 *    kapanis isini kuyruga koyduktan SONRA istenir:
 *      - ic klasor kapanirken: orijinal kapanistan sonra kopya oge icin;
 *      - ust klasorun icinden alt klasore uygulama atilinca: oge kopyalanip
 *        bekletilir, ust klasor kapandiktan sonra cizilir.
 *    Ic klasorden ust klasore donulunce ust klasorun resmi de yenilenir.
 *    Sinir: Shell cizilen resmi bellekte tutar ve sadece ana menudeki
 *    ogeler icin yeniler; ic klasorun yeni resmi yeniden baslatinca gorunur.
 *    (2.20-2.25'te denenen onbellek yenileme yollari kaldirildi: biri ise
 *    yaramadi, onbellekten atma ise Shell'i kilitledi.)
 *
 * Acilis: sabit 20 sn yerine profilin Shell global yoneticisi ve onun
 * gorunum (+0x24) / kuyruk (+0x4) alanlari dolana kadar 100 ms'de bir
 * bekler, sonra 1 sn daha bekleyip kancalari takar (en fazla 60 sn).
 *
 * Log: her acilista yeni log.txt; onceki acilisin logu log.prev.txt.
 * Yedek: 1.0.0'dan itibaren eklenti app.db yedegi almaz; ilk yedegi kurulum
 * uygulamasi (installer/) bir kez alir.
 *
 * SceShell segment boyutlari ve sabit kod imzalariyla profil secilir; her
 * kanca noktasi secilen surumun beklenen koduyla karsilastirilir.
 * Ayar: ux0:data/nestfolder/disable, .../snapshot, .../delay20
 */
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include "shell_profiles.h"

/* ===================================================================
 *  taiHEN
 * =================================================================== */
typedef uintptr_t tai_hook_ref_t;
struct _tai_hook_user { uintptr_t next; void *func; void *old; };
typedef struct {
	SceSize size;
	SceUID modid;
	uint32_t module_nid;
	char name[27];
	uintptr_t exports_start, exports_end, imports_start, imports_end;
} tai_module_info_t;
typedef struct {
	SceSize size;
	SceUID modid;
	int segidx;
	uint32_t offset;
	int thumb;
	const void *source;
	SceSize source_size;
} tai_offset_args_t;
int taiGetModuleInfo(const char *module, tai_module_info_t *info);
SceUID taiHookFunctionOffsetForUser(tai_hook_ref_t *p_hook, tai_offset_args_t *args);
int taiHookRelease(SceUID tai_uid, tai_hook_ref_t hook);
SceUID taiInjectDataForUser(tai_offset_args_t *args);
int taiInjectRelease(SceUID tai_uid);

#define TAI_NEXT(ref) ({ \
	struct _tai_hook_user *cur_ = (struct _tai_hook_user *)(ref); \
	struct _tai_hook_user *nx_ = (struct _tai_hook_user *)cur_->next; \
	nx_ ? nx_->func : cur_->old; })

typedef uint32_t (*fn4_t)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*str_assign_t)(uint32_t str, const char *src, int len);   /* paf::string::assign */
static str_assign_t shell_str_assign;

/* ===================================================================
 *  LOG  (printf bicimli, satir sonu otomatik eklenir)
 * =================================================================== */
#define NEST_DATA_DIR "ux0:data/nestfolder"
#define NEST_LOG_PATH NEST_DATA_DIR "/log.txt"
#define NEST_LOG_MAX  512

static int nest_log_dir_ready = 0;

void nest_log(const char *fmt, ...)
{
	char buf[NEST_LOG_MAX];
	va_list ap;
	va_start(ap, fmt);
	int n = sceClibVsnprintf(buf, sizeof(buf) - 2, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n >= (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 3;
	buf[n++] = '\n';
	buf[n]   = '\0';

	if (!nest_log_dir_ready) {
		sceIoMkdir("ux0:data", 0777);
		sceIoMkdir(NEST_DATA_DIR, 0777);
		nest_log_dir_ready = 1;
	}
	SceUID fd = sceIoOpen(NEST_LOG_PATH,
	                      SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
	if (fd < 0) return;
	sceIoWrite(fd, buf, n);
	sceIoClose(fd);
}

/* ===================================================================
 *  Ayarlar / SceShell imzalari
 * =================================================================== */
#define DISABLE_PATH     NEST_DATA_DIR "/disable"

static const shell_profile_t *shell_profile;

static const uint8_t EXPECT_OPEN[16]   = {0x2d,0xe9,0xf0,0x41,0x43,0xf2,0x44,0x03,0xc8,0xf2,0x61,0x13,0x1b,0x68,0x0d,0x1c};
static const uint8_t EXPECT_CLOSE[16]  = {0x70,0xb5,0x43,0xf2,0x44,0x01,0xc8,0xf2,0x61,0x11,0x09,0x68,0xc4,0xb2,0xd1,0xf8};
static const uint8_t EXPECT_FL_ADD[16] = {0x2d,0xe9,0xf0,0x43,0x85,0xb0,0x47,0xf6,0x44,0x49,0xce,0xf2,0x02,0x09,0xd9,0xf8};
static const uint8_t EXPECT_FL_DEL[16] = {0x2d,0xe9,0xf0,0x41,0x84,0xb0,0x47,0xf6,0x44,0x48,0xce,0xf2,0x02,0x08,0xd8,0xf8};
static const uint8_t EXPECT_ICONCAPTURE[16] = {0x2d,0xe9,0xf0,0x41,0x86,0xb0,0x40,0xf6,0x44,0x08,0xce,0xf2,0x01,0x08,0xd8,0xf8};
static const uint8_t EXPECT_ISFOLDER[16] = {0x40,0x6b,0x20,0xb1,0x40,0x6a,0x05,0x28,0x01,0xd1,0x01,0x20,0x00,0xe0,0x00,0x20};
static const uint8_t EXPECT_MKFOLDERJOB[16] = {0x2d,0xe9,0xf0,0x4f,0x87,0xb0,0x06,0x91,0x10,0x99,0x04,0x91,0x00,0x25,0xdd,0xf8};
static const uint8_t EXPECT_STR_ASSIGN[16]  = {0x2d,0xe9,0xf0,0x41,0x06,0x1c,0x30,0x68,0x0d,0x1c,0x14,0x1c,0x88,0x42,0x2f,0xd0};
static const uint8_t EXPECT_WSTR_ASSIGN[16] = {0x70,0xb5,0x0c,0x1c,0x05,0x1c,0x84,0x42,0x2d,0xd0,0x4e,0xf6,0x58,0x71,0x28,0x68};
static const uint8_t EXPECT_RELOAD[16] = {0x2d,0xe9,0xf0,0x4f,0xad,0xf6,0xec,0x0d,0x4b,0xf6,0x34,0x7b,0xce,0xf2,0x01,0x0b};
static const uint8_t EXPECT_CAPFIN[16] = {0x30,0xb5,0x83,0xb0,0x4b,0xf6,0x34,0x75,0xce,0xf2,0x01,0x05,0x29,0x68,0x02,0x91};
static const uint8_t EXPECT_IMGGET[16] = {0x2d,0xe9,0xf0,0x43,0x99,0xb0,0x0f,0x1c,0x4b,0xf6,0x34,0x79,0xce,0xf2,0x01,0x09};
static const uint8_t EXPECT_CAP_CALL[12] = {0x09,0xa9,0x28,0x1c,0x00,0x22,0x00,0x23,0x05,0xf0,0xb9,0xf8};
static const uint8_t EXPECT_CAP_POS[6]   = {0xdc,0xf8,0x08,0x00,0x08,0x90};
static const uint8_t EXPECT_CAP_LIST[4]  = {0xdd,0xf8,0x44,0x80};
static const uint8_t EXPECT_FLDR_PARAM[18] = {0x44,0xf2,0xa1,0x50,0x4e,0xf6,0x98,0x36,0xc8,0xf2,0x12,0x10,0x1a,0x90,0xce,0xf2,0x00,0x06};

static uint32_t shell_seg1;
static tai_hook_ref_t ref_open, ref_close, ref_fladd, ref_fldel, ref_mkjob, ref_isfolder, ref_capture;
static tai_hook_ref_t ref_reload, ref_capfin, ref_imgget;
static SceUID uid_ring = -1;
static SceUID uid_open = -1, uid_close = -1, uid_fladd = -1, uid_fldel = -1, uid_mkjob = -1, uid_isfolder = -1, uid_capture = -1;
static SceUID uid_reload = -1, uid_capfin = -1, uid_imgget = -1, uid_capcall = -1;
static SceUID uid_move = -1, uid_moveend = -1, uid_layout = -1;
static SceUID uid_menuctor = -1, uid_menusel = -1, uid_mkcall = -1, uid_dbcall = -1;
static tai_hook_ref_t ref_menuctor;
static tai_hook_ref_t ref_move, ref_moveend, ref_layout;
static uint32_t gate1_ret, gate2_ret;   /* GATE cagrilarinin donus adresleri (|1) */
static int snapshot_mode;               /* 1: eski kopya davranisi */

static int span_ok(uint32_t p, uint32_t bytes)
{
	return p >= 0x81000000u && p < 0xA0000000u && bytes <= 0xA0000000u - p;
}
static int ptr_ok(uint32_t p) { return p >= 0x81000000u && p < 0xA0000000u && (p & 3) == 0; }
static uint32_t rd32(uint32_t a) { return ptr_ok(a) ? *(const uint32_t *)a : 0; }
static void cpy32(uint32_t *d, uint32_t src, unsigned n)
{
	for (unsigned i = 0; i < n / 4; i++) d[i] = rd32(src + i * 4);
}
static uint32_t open_folder_now(void)
{
	return shell_profile ? rd32(rd32(shell_seg1 + shell_profile->seg1_g) + 0xfc) : 0;
}

/* ===================================================================
 *  h slotlari
 *  En kotu durumda kullanilan slot: NEST_MAX (yigin) + 1 (mevcut) + 1 (yeni)
 * =================================================================== */
#define NEST_MAX 4
#define MAX_NEST_LEVEL 2   /* ust klasor + 1 ic klasor */
#define NSLOT 16
_Static_assert(NSLOT >= NEST_MAX + 2, "NSLOT yetersiz");

typedef struct { uint32_t obj, ctrl, rctrl; int used; } hslot_t;
static hslot_t hslots[NSLOT];
static int slot_rr, cur_slot = -1;
static int nest_stack[NEST_MAX], nest_depth, in_internal;

static int slot_find_free(void)
{
	for (int k = 0; k < NSLOT; k++) {
		int i = (slot_rr + k) % NSLOT;
		if (!hslots[i].used) return i;
	}
	return -1;
}
static int slot_take_at(int i, uint32_t h)
{
	if (i < 0 || i >= NSLOT || hslots[i].used) return -1;
	uint32_t obj = rd32(h), ctrl = rd32(h + 4);
	if (!ptr_ok(obj) || !ptr_ok(ctrl) || !ptr_ok(ctrl+4)) return -1;
	slot_rr = (i + 1) % NSLOT;
	if (ctrl) __atomic_fetch_add((int *)(ctrl + 4), 1, __ATOMIC_SEQ_CST);
	hslots[i].obj = obj; hslots[i].ctrl = ctrl; hslots[i].rctrl = 0; hslots[i].used = 1;
	return i;
}
static int slot_take(uint32_t h) { return slot_take_at(slot_find_free(), h); }
/* Referansi birak, ama asla 1'in altina indirme: son referans bizdeyse
 * nesne silinmez (kucuk bir sizinti), Shell'in yikicisini bizim thread'imizden
 * tetiklememek icin. */
static void ref_drop(uint32_t ctrl)
{
	if (!ctrl) return;
	int *p = (int *)(ctrl + 4);
	int v = __atomic_load_n(p, __ATOMIC_SEQ_CST);
	while (v > 1 && !__atomic_compare_exchange_n(p, &v, v - 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
}
static void slot_release(int i)
{
	if (i < 0 || i >= NSLOT || !hslots[i].used) return;
	ref_drop(hslots[i].ctrl);
	ref_drop(hslots[i].rctrl);
	hslots[i].rctrl = 0;
	hslots[i].used = 0;
}
static void nest_clear(void)
{
	while (nest_depth > 0) slot_release(nest_stack[--nest_depth]);
	slot_release(cur_slot);
	cur_slot = -1;
}

/* ===================================================================
 *  fake item: SLOT basina tampon (derinlik basina degil)
 * =================================================================== */
static uint32_t fake_item[NSLOT][0x48 / 4];
static uint32_t fake_ctrl[NSLOT][4];
static uint32_t snap_icon[NSLOT][0x60 / 4];
static uint32_t snap_fi[NSLOT][0x40 / 4];
static uint32_t fake_cont[NSLOT][64];   /* slot basina taklit kap */
static uint32_t fake_cont_vt[64];       /* ortak vtable */
#define CONT_X_WORD (0x98 / 4)          /* kap+0x98: sayfa kimligi */

static void fake_deleter(uint32_t obj) { (void)obj; }
static uint32_t nop_fn(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{ (void)a; (void)b; (void)c; (void)d; return 0; }
/* vtable[7] (+0x1c): saklanan sayfa kimligini dondur */
static uint32_t cont_get_x(uint32_t cont)
{ return ((const uint32_t *)cont)[CONT_X_WORD]; }

/* Gercek ogenin kabindan sayfa kimligini Shell'in kendi fonksiyonuyla al.
 * Ic klasor acilisinda, Shell ust klasoru kapatip ogeleri yok etmeden ONCE
 * cagrilir. */
static uint32_t shell_seg0_lo, shell_seg0_hi;
typedef uint32_t (*fn1_t)(uint32_t);
static uint32_t real_cont_x(uint32_t item)
{
	uint32_t cont = rd32(item + 0x14);
	/* Bulunamazsa -1: 0, ana ekranin ilk sayfasidir ve Shell'e "0. sayfa,
	 * n. yuva" gibi gecerli bir yer gosterirdi. */
	uint32_t vt = rd32(cont), f7 = rd32(vt + 0x1c);
	uint32_t x = 0xFFFFFFFFu;
	if (f7 >= shell_seg0_lo && f7 < shell_seg0_hi)
		x = ((fn1_t)f7)(cont);
	return x;
}

/* Bekleyen cizim: ust klasorun icinden alt klasore uygulama atilinca alt
 * klasor ogesinin kopyasi; ust klasor kapanana kadar bekler. */
#define NPEND 20
static uint32_t pend_item[NPEND][0x48 / 4];
static uint32_t pend_ctrl[NPEND][4];
static uint32_t pend_cont[NPEND][64];
static uint32_t pend_rec[NPEND], pend_rctrl[NPEND];
static uint32_t pend_late[NPEND];   /* bir sonraki bosaltmada birakilacak referanslar */
static int pend_used[NPEND];

/* paf::wstring: {ptr, len}; bos isaretci Shell kodundan okunur. */
typedef void (*wstr_assign_t)(uint32_t dst, uint32_t src);
static wstr_assign_t shell_wstr_assign;
static uint32_t paf_wempty;

/* Kopyanin ad alanina gercek ogenin adinin KENDI kopyasini koy. prev: bu
 * yuvanin onceki kullanimindan kalan, bize ait metin (ya da 0). */
static void fake_own_title(uint32_t *fitem, uint32_t prev_ptr, uint32_t prev_len, uint32_t real)
{
	if (!paf_wempty) { fitem[1] = 0; fitem[2] = 0; return; }
	fitem[1] = prev_ptr ? prev_ptr : paf_wempty;
	fitem[2] = prev_ptr ? prev_len : 0;
	if (shell_wstr_assign && rd32(real + 4))
		shell_wstr_assign((uint32_t)fitem + 4, real + 4);   /* eskisini serbest birakir */
	else if (!shell_wstr_assign) { fitem[1] = paf_wempty; fitem[2] = 0; }
}

static uint32_t build_fake(int k, uint32_t item)
{
	for (int i = 0; i < 64; i++) fake_cont_vt[i] = (uint32_t)nop_fn;
	fake_cont_vt[0x1c / 4] = (uint32_t)cont_get_x;
	for (int i = 0; i < 64; i++) fake_cont[k][i] = 0;
	fake_cont[k][0] = (uint32_t)fake_cont_vt;
	fake_cont[k][1] = 1;
	fake_cont[k][CONT_X_WORD] = real_cont_x(item);
	uint32_t ic = rd32(item + 0x34);
	uint32_t prev_ptr = fake_item[k][1], prev_len = fake_item[k][2];
	if (prev_ptr == paf_wempty) prev_ptr = 0;
	cpy32(fake_item[k], item, sizeof(fake_item[k]));
	fake_own_title(fake_item[k], prev_ptr, prev_len, item);
	if (snapshot_mode) {
		uint32_t fi = rd32(ic + 0x4c);
		if (ic) cpy32(snap_icon[k], ic, sizeof(snap_icon[k]));
		if (fi) {
			cpy32(snap_fi[k], fi, sizeof(snap_fi[k]));
			snap_icon[k][0x4c / 4] = (uint32_t)snap_fi[k];
		}
	}
	uint32_t fk = (uint32_t)fake_item[k];
	fake_item[k][0x10 / 4] = 0;
	fake_item[k][0x14 / 4] = (uint32_t)fake_cont[k];
	fake_item[k][0x30 / 4] = 0;
	/* +0x34/+0x38: kayit ve kontrol blogu. 2.8: gercek kayit (+0x38 zaten
	 * ogeden kopyalandi); eski davranista statik kopya. */
	if (snapshot_mode) fake_item[k][0x34 / 4] = (uint32_t)snap_icon[k];
	else               fake_item[k][0x34 / 4] = ic;
	fake_ctrl[k][0] = fk;
	fake_ctrl[k][1] = 0x40000000;
	fake_ctrl[k][2] = 0x40000000;
	fake_ctrl[k][3] = (uint32_t)fake_deleter;
	fake_item[k][0x40 / 4] = fk;
	fake_item[k][0x44 / 4] = (uint32_t)fake_ctrl[k];
	return fk;
}

/* Kopya ogeyi verilen tamponlara kur (bekleyen cizim icin). Kopya gercek
 * kaydi gosterir ve kaydin referansini artirir. */
static void pend_add_x(uint32_t item, uint32_t x)
{
	uint32_t rec = rd32(item + 0x34), rc = rd32(item + 0x38);
	if (!ptr_ok(rec) || !ptr_ok(rc) || !ptr_ok(rc + 4) || x == UINT32_MAX ||
	    rd32(item + 0x20) >= 10) return;
	for (int i = 0; i < NPEND; i++)
		if (pend_used[i] && pend_rec[i] == rec) {
			pend_item[i][0x20 / 4] = rd32(item + 0x20);
			pend_cont[i][CONT_X_WORD] = x;
			return;
		}   /* zaten bekliyor */
	int k = -1;
	for (int i = 0; i < NPEND; i++) if (!pend_used[i] && !pend_late[i]) { k = i; break; }
	if (k < 0) return;
	for (int i = 0; i < 64; i++) fake_cont_vt[i] = (uint32_t)nop_fn;
	fake_cont_vt[0x1c / 4] = (uint32_t)cont_get_x;
	for (int i = 0; i < 64; i++) pend_cont[k][i] = 0;
	pend_cont[k][0] = (uint32_t)fake_cont_vt;
	pend_cont[k][1] = 1;
	pend_cont[k][CONT_X_WORD] = x;
	cpy32(pend_item[k], item, sizeof(pend_item[k]));
	pend_item[k][1] = paf_wempty; pend_item[k][2] = 0;   /* gercek ogenin metnini paylasma */
	uint32_t fk = (uint32_t)pend_item[k];
	pend_item[k][0x10 / 4] = 0;
	pend_item[k][0x14 / 4] = (uint32_t)pend_cont[k];
	pend_item[k][0x30 / 4] = 0;
	pend_ctrl[k][0] = fk;
	pend_ctrl[k][1] = 0x40000000;
	pend_ctrl[k][2] = 0x40000000;
	pend_ctrl[k][3] = (uint32_t)fake_deleter;
	pend_item[k][0x40 / 4] = fk;
	pend_item[k][0x44 / 4] = (uint32_t)pend_ctrl[k];
	__atomic_fetch_add((int *)(rc + 4), 1, __ATOMIC_SEQ_CST);
	pend_rec[k] = rec; pend_rctrl[k] = rc; pend_used[k] = 1;
}
static void pend_add(uint32_t item) { pend_add_x(item, real_cont_x(item)); }

/* ===================================================================
 *  Kancalar
 * =================================================================== */
static int is_fake_item(uint32_t p);
static void request_capture(uint32_t item);
static uint32_t open_folder_item(void) { uint32_t fc = open_folder_now(); return fc ? rd32(fc + 0x68) : 0; }

/* Ust klasor kapandi: bekleyen cizimleri iste ve kayit referanslarini birak */
static void pend_flush(void)
{
	/* Onceki turun referanslari: o cizim isleri coktan bitti */
	for (int k = 0; k < NPEND; k++) { ref_drop(pend_late[k]); pend_late[k] = 0; }
	for (int k = 0; k < NPEND; k++) {
		if (!pend_used[k]) continue;
		request_capture((uint32_t)pend_item[k]);
		/* Kayit referansini is calisirken tutmaya devam et */
		pend_late[k] = pend_rctrl[k];
		pend_used[k] = 0;
	}
}
/* Ic klasorden disari surukleme (asagida) */
static int dragout_wanted(uint32_t lr, uint32_t parent_obj);
static void dragout_handoff(uint32_t inner, uint32_t parent_obj, uint32_t parent_ctrl);
static int skip_closing_capture;
static uint32_t remove_close_ret;    /* RemoveApp icindeki kapatma cagrisinin donusu */
static void inner_removed(uint32_t inner, uint32_t pobj);
static void find_remove_close(const uint8_t *seg0, const shell_profile_t *p);

static uint32_t open_hook(uint32_t h, uint32_t a, uint32_t b, uint32_t c)
{
	uint32_t obj = rd32(h);
	uint32_t fc = open_folder_now();
	if (!ptr_ok(obj)) return 0;
	if (in_internal)
		return ((fn4_t)TAI_NEXT(ref_open))(h, a, b, c);
	uint32_t *pview = (uint32_t *)(shell_seg1 + shell_profile->seg1_view);
	uint32_t r;
	if (fc != 0 && (cur_slot < 0 || hslots[cur_slot].obj != obj)) {
		/* 2 seviye siniri: zaten bir ic klasordeysek (nest_depth>=1) daha
		 * derine inme, dokunusu yoksay. */
		if (nest_depth >= MAX_NEST_LEVEL - 1)
			return 0;
		/* Yeni olusturulan klasorun icerik sayfasi henuz belli degil */
		if (cur_slot < 0 || !ptr_ok(rd32(rd32(obj + 0x34) + 0x4c)) ||
		    !ptr_ok(rd32(obj + 0x38)) || !ptr_ok(rd32(obj + 0x38) + 4) ||
		    rd32(obj + 0x20) >= 10 || rd32(obj + 0x14) != fc)
			return 0;
		/* Klasor icinde klasor. Slot alinamazsa orijinal acilisa DUSME:
		 * o yol Shell'i cokerten yol. Acilisi yoksay. */
		int s = slot_find_free();
		if (s < 0) return 0;
		uint32_t fk = build_fake(s, obj);
		if (fake_cont[s][CONT_X_WORD] == UINT32_MAX) return 0;
		if (slot_take_at(s, fk + 0x40) < 0) return 0;
		{
			/* Shell asagida acik klasoru kapatip ogeleri yok edecek; kayit
			 * onlarla birlikte silinmesin diye referans al. */
			uint32_t rc = rd32(obj + 0x38);
			if (rd32(obj + 0x34) && ptr_ok(rc + 4)) {
				__atomic_fetch_add((int *)(rc + 4), 1, __ATOMIC_SEQ_CST);
				hslots[s].rctrl = rc;
			}
		}
		if (nest_depth >= NEST_MAX) {
			slot_release(nest_stack[0]);
			for (int i = 1; i < NEST_MAX; i++) nest_stack[i - 1] = nest_stack[i];
			nest_depth--;
		}
		nest_stack[nest_depth++] = cur_slot;
		cur_slot = s;
		in_internal = 1;
		((fn4_t)TAI_NEXT(ref_close))(0, 0, 0, 0);
		uint32_t pv = *pview;
		uint32_t destroy = rd32(rd32(pv) + 4);
		if (pv && (destroy < shell_seg0_lo || destroy >= shell_seg0_hi)) {
			in_internal = 0;
			nest_clear();
			return 0;
		}
		if (pv) {
			*pview = 0;
			((void (*)(uint32_t))destroy)(pv);
		}
		r = ((fn4_t)TAI_NEXT(ref_open))((uint32_t)&hslots[s], a, b, c);
		in_internal = 0;
	} else if (fc == 0) {
		nest_clear();
		cur_slot = slot_take(h);
		r = ((fn4_t)TAI_NEXT(ref_open))(h, a, b, c);
	} else {
		r = ((fn4_t)TAI_NEXT(ref_open))(h, a, b, c);
	}
	return r;
}

static uint32_t close_hook(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
	uint32_t lr = (uint32_t)__builtin_return_address(0);
	uint32_t closing = (!in_internal && nest_depth > 0 && cur_slot >= 0)
	                   ? hslots[cur_slot].obj : 0;
	int handoff = 0;
	if (closing && nest_stack[nest_depth - 1] >= 0) {
		hslot_t *ps = &hslots[nest_stack[nest_depth - 1]];
		handoff = is_fake_item(closing) && dragout_wanted(lr, ps->obj);
		if (handoff) dragout_handoff(closing, ps->obj, ps->ctrl);
	}
	/* Ic klasorun son uygulamasi silindi: Shell klasoru de sildi */
	uint32_t gone = closing && remove_close_ret && (lr | 1u) == remove_close_ret &&
	                is_fake_item(closing) && nest_stack[nest_depth - 1] >= 0
	                ? hslots[nest_stack[nest_depth - 1]].obj : 0;
	uint32_t r = ((fn4_t)TAI_NEXT(ref_close))(a0, a1, a2, a3);
	if (in_internal || open_folder_now() != 0) return r;
	if (gone && !is_fake_item(gone)) {
		inner_removed(closing, gone);
		closing = 0;
	}
	/* Ic klasor kapandi. Shell icerigi app.db'ye yazan isi kapanista kuyruga
	 * koydu; cizimi simdi istersek ondan sonra calisir ve yeni icerigi okur. */
	if (closing && is_fake_item(closing) && !handoff && !skip_closing_capture)
		request_capture(closing);
	if (nest_depth > 0 && ((a0 & 0xff) == 1 || handoff) && nest_stack[nest_depth - 1] >= 0) {
		int parent = nest_stack[--nest_depth];
		slot_release(cur_slot);
		cur_slot = parent;
		in_internal = 1;
		((fn4_t)TAI_NEXT(ref_open))((uint32_t)&hslots[parent], 0, 0, 0);
		in_internal = 0;
		/* Ust klasorun resmi ic klasorun resmini iceriyor: onu da yenile.
		 * Is kuyrugu sirali, ic klasorun isinden sonra calisir. */
		uint32_t po = hslots[parent].obj;
		if (po && !is_fake_item(po) && !handoff) request_capture(po);
	} else {
		nest_clear();
		pend_flush();   /* ana menuye donuldu: bekleyen cizimler */
	}
	return r;
}

/* Klasor listesine titleId'si bos oge eklenmesini/cikarilmasini engelle */
static uint32_t fladd_hook(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
	if (a1 == 0) return 0;
	uint32_t r = ((fn4_t)TAI_NEXT(ref_fladd))(a0, a1, a2, a3);
	/* Klasor icindeyken alt klasore uygulama atildi: normal Vita'da bu durum
	 * olmadigi icin Shell alt klasorun ikonunu cizmez. Icerik app.db'ye ust
	 * klasor kapanirken yazilacak; ogeyi kopyalayip o ana kadar beklet. */
	if (!in_internal && open_folder_now() != 0 && !is_fake_item(a0) &&
	    a0 != open_folder_item())
		pend_add(a0);
	return r;
}
static uint32_t fldel_hook(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{ if (a1 == 0) return 0; return ((fn4_t)TAI_NEXT(ref_fldel))(a0, a1, a2, a3); }

/* "Oge klasor mu?". Orijinali hic cagrilmaz: icindeki
 * cbz, taiHEN'in kopyaladigi trampolinde bozulur. Mantik birebir ayni.
 * Birakma fonksiyonundaki iki kontrol noktasindan (GATE1/GATE2) gelirse
 * "item" suruklenen ogedir ve 1 donusu birakmayi reddeder:
 *   ana menu (klasor acik degil)   -> 0: serbest; ancak suruklenen
 *                                      titleId'si bos bir klasorse 1
 *                                      (listeye eklenemez, gorunmez olurdu)
 *                                      ya da icinde klasor varsa 1 (3. seviye)
 *   bir klasorun icindeyiz           -> suruklenen klasorse 1, uygulamaysa 0 */
/* Klasor kaydinin listesinde (paf::vector<paf::string>, eleman 12 bayt) FLDR +
 * 5 rakam var mi? Shell listeyi acilista app.db'den tum ogelerle doldurur,
 * sonra fl_add/fl_del ile gunceller; titleId'siz klasor ic klasor olamaz. */
static int has_subfolder(uint32_t rec)
{
	uint32_t fi = rd32(rec + 0x4c), v = rd32(fi), n = rd32(fi + 4);
	if (!ptr_ok(fi) || n > 64 || (n && (!ptr_ok(v) || !span_ok(v, n*12)))) return 1;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t p = rd32(v + 12 * i);
		if (rd32(v + 12 * i + 4) != 9) continue;
		if (!span_ok(p,9)) return 1;
		const char *t = (const char *)p;
		int k = 4;
		if (t[0] != 'F' || t[1] != 'L' || t[2] != 'D' || t[3] != 'R') continue;
		while (k < 9 && t[k] >= '0' && t[k] <= '9') k++;
		if (k == 9) return 1;
	}
	return 0;
}
static uint32_t isfolder_hook(uint32_t item)
{
	uint32_t lr = (uint32_t)__builtin_return_address(0) | 1u;
	uint32_t rec = rd32(item + 0x34);
	uint32_t is_folder = (rec && rd32(rec + 0x24) == 5) ? 1u : 0u;
	if (lr == gate1_ret || lr == gate2_ret) {
		if (!ptr_ok(rec)) return 1;
		/* Burada "item" suruklenen oge; donus 1 = birakmayi reddet. */
		if (open_folder_now() == 0) {
			/* ana menu: serbest; titleId'si bos klasor baska klasore giremez */
			if (is_folder && (rd32(rec + 0x2c) != 9 || !span_ok(rd32(rec + 0x28),9) || has_subfolder(rec))) return 1u;
			return 0u;
		}
		return is_folder;                        /* klasor icinde: sadece uygulama */
	}
	return is_folder;
}

/* Klasor ikonu cizim istegi. Is, (kap+0x1c = sayfa no,
 * oge+0x20 = pos) satirinin reserved05 alanina resmi yazar; ad degistirme de
 * ayni satiri (kayit+0x08 = pos) kullanir. Kopya ogeler de buradan gecer. */
static int is_fake_item(uint32_t p)
{
	uint32_t lo = (uint32_t)fake_item, hi = lo + sizeof(fake_item);
	uint32_t plo = (uint32_t)pend_item, phi = plo + sizeof(pend_item);
	return (p >= lo && p < hi) || (p >= plo && p < phi);
}
static uint32_t capture_hook(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
	return ((fn4_t)TAI_NEXT(ref_capture))(a0, a1, a2, a3);
}
/* ===================================================================
 *  Ic klasor ikonunu aninda yenileme (1.0.1)
 *
 *  Shell klasor resmini "<icerik sayfa no>:<rowid>" anahtariyla bir resim
 *  onbelleginde tutar. Cizim isi yeni resmi app.db'ye yazar; bitiste
 *  bitis fonksiyonu ogeyi YALNIZCA ana menu sayfalarinda arar ve
 *  bulursa reload(oge, 1) ile onbellekten atip yeniden yukler. Ic klasorun
 *  ogesi acik klasorun yuvalarinda (fc+0x08 + 8*i, i<10; sayfalarla ayni
 *  duzen, 0xD3996) durdugu icin bulunamaz ve eski resim onbellekte kalir.
 *
 *  Eklenti, cizimini istedigi her oge icin rowid'i izler:
 *   1 = cizim istendi, 2 = cizim bitti (yenilenmeli).
 *  Ic klasorun ogesi, ust klasor acilirken kurucusunda (0xCFB92) resmini
 *  oge kurucusundan reload(oge, 0) ile onbellekten alir; durum 2 ise hemen
 *  reload(oge, 1) ile onbellekten atilip yeniden yuklenir. Acik klasorun
 *  fc+0x08 yuvalari bu anda bos oldugu icin bitiste arama yapilmaz.
 *  Shell bir ogeyi (onceden resmi varken) zorla yenilerse izleme biter.
 * =================================================================== */
#define NWATCH 24
typedef struct { uint32_t lo, hi; int state; } watch_t;
static watch_t watch[NWATCH];
static int watch_rr, in_reload;

static watch_t *watch_find(uint32_t lo, uint32_t hi)
{
	if (!lo && !hi) return 0;
	for (int i = 0; i < NWATCH; i++)
		if (watch[i].state && watch[i].lo == lo && watch[i].hi == hi) return &watch[i];
	return 0;
}
static void watch_request(uint32_t rec)
{
	if (uid_reload < 0 || uid_capfin < 0 || !rec) return;
	uint32_t lo = rd32(rec), hi = rd32(rec + 4);
	if (!lo && !hi) return;
	watch_t *w = watch_find(lo, hi);
	if (!w) {
		w = &watch[watch_rr];
		watch_rr = (watch_rr + 1) % NWATCH;
		w->lo = lo; w->hi = hi;
	}
	w->state = 1;
}

static int subicon_on;
static void request_capture(uint32_t item);

/* Acik sayfanin yuvalarinda rowid'i arar (sayfa+0x08 + 8*i, i<10) */
static uint32_t page_find(uint32_t page, uint32_t lo, uint32_t hi)
{
	if (!page) return 0;
	for (int i = 0; i < 10; i++) {
		uint32_t it = rd32(page + 8 + 8 * i), rec = it ? rd32(it + 0x34) : 0;
		if (rec && rd32(rec) == lo && rd32(rec + 4) == hi) return it;
	}
	return 0;
}

static void reload_now(uint32_t item, watch_t *w)
{
	if (in_reload) return;
	w->state = 0;
	in_reload = 1;
	((fn4_t)TAI_NEXT(ref_reload))(item, 1, 0, 0);
	in_reload = 0;
	/* Ust klasorun kucuk resmi ic klasorun resmini iceriyor: o cizilirken ic
	 * klasorun eski resmi onbellekte olabilirdi. Simdi bir kez daha ciz. */
	if (subicon_on) {
		uint32_t parent = open_folder_item();
		if (parent && parent != item) request_capture(parent);
	}
}

/* Shell reload(oge, zorla) */
static uint32_t reload_hook(uint32_t item, uint32_t force, uint32_t a2, uint32_t a3)
{
	uint32_t lr = (uint32_t)__builtin_return_address(0);
	uint32_t old = item ? rd32(item + 0x30) : 0;
	uint32_t r = ((fn4_t)TAI_NEXT(ref_reload))(item, force, a2, a3);
	if (in_reload || !item) return r;
	uint32_t rec = rd32(item + 0x34);
	if (!rec) return r;
	watch_t *w = watch_find(rd32(rec), rd32(rec + 4));
	if (!w) return r;
	if (w->state != 2) return r;
	/* Shell zorla yeniledi VE oncesinde resim vardi: kayit onbellekten atildi */
	if ((force & 0xff) && old) { w->state = 0; return r; }
	/* Ilk yukleme (zorla olsa da onceki resim yoktu) onbellekteki eski resmi
	 * verdi: bir kez zorla yenile */
	/* Klasor acilirken oge kurucusu (0xCFB92) resmi 0xCFD50'den yukler; bu
	 * anda widget ve kendine weak_ptr (+0x40) henuz yok. Reload widget
	 * yoksa ekran guncellemesini atlar. Gecerli oge: kurucudan gelen ya da
	 * tam kurulmus (+0x40 == oge). */
	uint32_t from = (lr & ~1u) - shell_seg0_lo;
	int valid = from == shell_profile->reload_from_ctor || rd32(item + 0x40) == item;
	if (!is_fake_item(item) && valid && rd32(item + 0x30))
		reload_now(item, w);
	return r;
}

/* ReloadFolderIconCaptureJob bitisi */
static uint32_t capfin_hook(uint32_t job, uint32_t a1, uint32_t a2, uint32_t a3)
{
	uint32_t lo = rd32(job + 0x30), hi = rd32(job + 0x34);
	watch_t *w = watch_find(lo, hi);
	if (w && w->state == 1) w->state = 2;                 /* ana menudeyse Shell yeniler */
	/* Ana menudeki ogeyi Shell kendisi yeniler (reload(oge, 1)); ic klasorun
	 * ogesi ise klasor acilirken kurulurken yenilenir (reload_hook). */
	uint32_t r = ((fn4_t)TAI_NEXT(ref_capfin))(job, a1, a2, a3);
	/* 1.1.0: ust klasor hala aciksa ogesi yuvalarda duruyor: hemen yenile */
	if (w && w == watch_find(lo, hi) && w->state == 2) {
		uint32_t it = page_find(open_folder_now(), lo, hi);
		if (it && rd32(it + 0x40) == it && rd32(it + 0x30)) reload_now(it, w);
	}
	return r;
}

/* ===================================================================
 *  Ust klasorun kucuk resminde ic klasorun resmi (1.0.1)
 *
 *  Cizim isi alt ogelerin resimlerini once onbellege alir:
 *  her alt kayit icin iconPath (+0x18) yolunu imgget(yol, &resim, 0, 0, 0)
 *  ile ister, {pos, resim} listesine koyar, sonra yuklenmeleri bekleyip
 *  cizer. Klasor kayitlarinin iconPath'i yok; klasor resmi
 *  "<icerik sayfa no>:<rowid>" anahtari ve ozel yukleyiciyle gelir
 *  (reload ve klasor yukleyicisi). Bu cagri noktasinda alt kayit bir klasorse
 *  istek ayni anahtar ve parametrelerle yapilir; resim onbellekte ana menu ve
 *  klasor icindeki ogeyle ortaktir.
 *  Alt kayit, cagirinin yigindan bulunur: [sp+0x20] = pos, [sp+0x44] =
 *  liste -> {veri, adet}, veri[i] = {kayit, kontrol}.
 *  Kapatmak icin: ux0:data/nestfolder/nosubicon
 *
 *  1.0.4: fonksiyonun girisi yerine yalnizca bu cagri (cap_child_ret - 4'teki
 *  BL) kendi kodumuza yonlendirilir. livearea_nolimits ayni fonksiyonun ilk 4
 *  baytini degistiriyor; girise kanca takmak bu yuzden birlikte calismiyordu.
 *  Artik fonksiyon normal yoldan cagrilir, girisindeki baska bir eklenti de
 *  calisir. BL +/-16 MB'a yetisir; eklenti daha uzaga yuklendiyse ve giris
 *  degismemisse eski giris kancasi kullanilir.
 * =================================================================== */
typedef uint32_t (*fn5_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static fn5_t imgget_direct;   /* Shell'in fonksiyonu (cagri yonlendirmesi) */
static uint32_t fldr_loader, paf_sempty;

static uint32_t cap_child_record(uint32_t csp)
{
	uint32_t pos = rd32(csp + 0x20), list = rd32(csp + 0x44);
	uint32_t vec = rd32(list), data = rd32(vec), n = rd32(vec + 4);
	if (!data || n == 0 || n > 64) return 0;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t rec = rd32(data + i * 8);
		if (rec && rd32(rec + 8) == pos) return rec;
	}
	return 0;
}

/* csp: cagiranin sp'si */
static uint32_t imgget_child(fn5_t next, uint32_t key, uint32_t out, uint32_t param,
                             uint32_t a3, uint32_t s0, uint32_t csp)
{
	if (param != 0 || !subicon_on)
		return next(key, out, param, a3, s0);

	uint32_t rec = cap_child_record(csp);
	uint32_t fi = rec ? rd32(rec + 0x4c) : 0;
	if (!rec || rd32(rec + 0x24) != 5 || !ptr_ok(fi) || rd32(rec + 4) != 0)
		return next(key, out, param, a3, s0);

	char buf[32];
	int len = sceClibSnprintf(buf, sizeof(buf), "%d:%u", (int)rd32(fi + 0x14), (unsigned)rd32(rec));
	uint32_t str[4] = {paf_sempty, 0, 0, 0};
	shell_str_assign((uint32_t)str, buf, len);

	/* Reload fonksiyonunun klasor parametreleri (sp+0x50, 0x54 bayt) */
	uint32_t pr[0x54 / 4];
	sceClibMemset(pr, 0, sizeof(pr));
	uint8_t *pb = (uint8_t *)pr;
	pb[0x00] = 1; pb[0x01] = 1; pr[0x04 / 4] = 0xFFFFFFFFu; pb[0x08] = 1;
	pr[0x18 / 4] = fldr_loader; pr[0x38 / 4] = 1; pr[0x40 / 4] = 0xFFFFFFFFu;

	uint32_t r = next((uint32_t)str, out, (uint32_t)pr, 0, 0);
	if (str[0] != paf_sempty && str[0])
		shell_str_assign((uint32_t)str, NULL, 0);
	return r;
}

/* Yalnizca cizim isinin cagrisi buraya gelir (BL yonlendirmesi). BL kip
 * degistirmez: fonksiyon Thumb olmali. */
__attribute__((target("thumb"), noinline))
static uint32_t capcall_hook(uint32_t key, uint32_t out, uint32_t param, uint32_t a3, uint32_t s0)
{
	return imgget_child(imgget_direct, key, out, param, a3, s0, (uint32_t)&s0);
}

/* Yedek yol: fonksiyonun girisi; cizim isi disindaki cagrilar aynen gecer */
static uint32_t imgget_hook(uint32_t key, uint32_t out, uint32_t param, uint32_t a3, uint32_t s0)
{
	fn5_t next = (fn5_t)TAI_NEXT(ref_imgget);
	uint32_t lr = ((uint32_t)__builtin_return_address(0) & ~1u) - shell_seg0_lo;
	if (lr != shell_profile->cap_child_ret)
		return next(key, out, param, a3, s0);
	return imgget_child(next, key, out, param, a3, s0, (uint32_t)&s0);
}

static void request_capture(uint32_t item)
{
	if (uid_capture < 0 || !item) return;
	watch_request(rd32(item + 0x34));
	capture_hook(item, 0, 0, 0);
}

/* ===================================================================
 *  Ic klasorden disari surukleme (1.1.0)
 *
 *  Shell'de suruklenen oge klasorun disinda ~0,7 sn tutulunca iconMove
 *  klasoru kapatir (0xB5E40) ve odaktaki ana ekran sayfasini dondurur; oge
 *  oraya devredilir. Uygulama ana ekrandaki bir klasorun ustunde
 *  bekletilince ise klasoru acip SAYFASINI dondurur. Ic klasorden cikista
 *  ikinci davranis kullanilir: kapanis cagrisinda ust klasor yeniden acilir
 *  ve iconMove'un donusu onun sayfasi olur. Yerlestirme, app.db yazimi ve
 *  ust klasorun resmi Shell'in kendi yoludur.
 *
 *  Beklemeden, klasorun disinda birakilirsa (sayfa+0x5c == -1): birakma
 *  hedefi olarak ust klasorun ana ekrandaki ogesi verilir; Shell ogeyi
 *  "klasore atildi" gibi ust klasore koyar.
 *
 *  Ust klasor acildiginda parmak hala ekranin kenarindadir; Shell bunu "bu
 *  klasorden de cikiyor" sayip 0,7 sn sonra ana ekrana gecerdi. Uygulama bir
 *  kez ust klasorun icine girene kadar cikis suresi sifirlanir; girmeden
 *  birakilirsa ust klasorun ilk bos yuvasina konur.
 *
 *  Tuslarla tasirken (kare + yon tuslari) simgenin parmaktan gelen bir yeri
 *  yok: Shell, yuvasi olmayan simgenin baslangic yuvasini birakma hedefinden
 *  okur (MoveDrag; hedef bossa hicbir sey yapmaz). Klasoru ustunde bekleyerek
 *  acista hedef o klasordur. Ust klasoru acarken hedef olarak onun kopyasi
 *  (key_tgt) verilir; sayfa yuklenince kopyanin yuvasi ilk bos yuva yapilir.
 *
 *  Ust klasorde yer yoksa hicbiri yapilmaz: eskisi gibi ana ekrana gider.
 *
 *  Bosalan ic klasor: Shell bosalan klasoru yalnizca ana ekran sayfalarinda
 *  arayip siler. Duzen isine (kaynak: ust klasor/yuva, hedef: -1/-1) satiri
 *  eklenir; Shell'in ana ekrandaki bos klasor icin ekledigi satirin aynisi.
 *
 *  Uygulama ust klasorden gecip ana ekrana gittiyse ve ust klasorde ic
 *  klasorden baska bir sey yoksa ust klasor de bosalir: onun ana ekrandaki
 *  satiri da eklenir ve ogesi silinir (1.1.2).
 *
 *  Kapatmak icin: ux0:data/nestfolder/nodragout
 *  Oge: +0x14 sayfa, +0x20 yuva, +0x34 kayit. Kayit: +0x28 titleId,
 *  +0x4c klasor {+0x10 adet, +0x14 sayfa kimligi}. Sayfa: +0x04 tur,
 *  +0x08 yuvalar, +0x5c birakma yuvasi, +0x68 klasorun ogesi.
 * =================================================================== */
typedef uint32_t (*fn2_t)(uint32_t, uint32_t);
typedef uint32_t (*fn3_t)(uint32_t, uint32_t, uint32_t);
typedef uint32_t (*fn10_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                           uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static int dragout_on;
static uint32_t leave_ret;          /* iconMove icindeki kapatma cagrisinin donusu */
static uint32_t drop_target;        /* birakma hedefi (SharedPtr) */
static uint32_t leave_time;         /* klasor disinda gecen sure (float) */
static uint32_t entered_flag, opened_flag;  /* klasore yeni girildi (bekleme 2 sn) */
static fn2_t shell_can_add, shell_icon_remove;
static fn3_t shell_icon_delete;
static fn5_t shell_put_icon;        /* (sayfa, oge&, yuva, tasi, listeye ekle) */

static uint32_t mv_icon;            /* iconMove surerken suruklenen oge */
static int mv_handoff;

/* Ust klasore devredilen surukleme; birakilinca biter */
static struct {
	int on, inside;                 /* inside: oge ust klasorun icine girdi */
	uint32_t item[0x48 / 4], x;     /* ic klasorun ogesinin kopyasi, sayfa kimligi */
	uint32_t rec, rctrl, pobj, pctrl, slot;
} ho;

/* Bosalan ic klasorun satirini ekleyen duzen isi baglami */
static struct {
	int on, done, outer;            /* outer: ust klasor de bosaldi ve silindi */
	uint32_t rec, pobj, pctrl, page, slot, item;
} kill_ctx;

static uint32_t fi_of(uint32_t item) { uint32_t rec = item ? rd32(item + 0x34) : 0; return rec ? rd32(rec + 0x4c) : 0; }
static uint32_t tid_of(uint32_t rec) { uint32_t p = rd32(rec + 0x28); return (rd32(rec + 0x2c) && ptr_ok(p & ~3u)) ? p : 0; }
static void ref_add(uint32_t ctrl) { if (ctrl) __atomic_fetch_add((int *)(ctrl + 4), 1, __ATOMIC_SEQ_CST); }

/* Ust klasorun ana ekrandaki gercek ogesi, uygulamayi alabilir mi? */
static int parent_takes(uint32_t pobj, uint32_t icon)
{
	if (!pobj || is_fake_item(pobj) || !icon) return 0;
	uint32_t page = rd32(pobj + 0x14), rec = rd32(icon + 0x34);
	if (!page || rd32(page + 4) != 0 || !rd32(pobj + 0x10) || !fi_of(pobj) || !rec) return 0;
	if (rd32(rec + 0x24) == 5) return 0;
	uint32_t tid = tid_of(rec);
	return tid && (shell_can_add(pobj, tid) & 0xff);
}

static int dragout_wanted(uint32_t lr, uint32_t parent_obj)
{
	return dragout_on && mv_icon && (lr | 1u) == leave_ret && parent_takes(parent_obj, mv_icon);
}
static void ho_end(void)
{
	if (!ho.on) return;
	ref_drop(ho.rctrl);
	ref_drop(ho.pctrl);
	ho.on = 0;
}
static void dragout_handoff(uint32_t inner, uint32_t pobj, uint32_t pctrl)
{
	ho_end();
	cpy32(ho.item, inner, sizeof(ho.item));
	ho.x = cont_get_x(rd32(inner + 0x14));
	ho.rec = rd32(inner + 0x34); ho.rctrl = rd32(inner + 0x38);
	if (!ptr_ok(ho.rctrl + 4)) ho.rctrl = 0;
	ho.pobj = pobj; ho.pctrl = pctrl;
	ho.slot = rd32(inner + 0x20);
	ref_add(ho.rctrl);
	ref_add(ho.pctrl);
	ho.on = 1; ho.inside = 0;
	mv_handoff = 1;
}

static void set_drop_target(uint32_t obj, uint32_t ctrl)
{
	ref_add(ctrl);
	*(uint32_t *)drop_target = obj;
	*(uint32_t *)(drop_target + 4) = ctrl;
}

/* Tuslarla tasima icin gecici birakma hedefi: ust klasorun ogesinin kopyasi */
static uint32_t key_tgt[0x48 / 4], key_ctrl[4];
static int key_ready;               /* yuvasi secildi */
static int page_opened(uint32_t page);
static void key_begin(void)
{
	uint32_t k = (uint32_t)key_tgt;
	cpy32(key_tgt, ho.pobj, sizeof(key_tgt));
	key_ctrl[0] = k; key_ctrl[1] = 0x40000000; key_ctrl[2] = 0x40000000;
	key_ctrl[3] = (uint32_t)fake_deleter;
	key_tgt[0x40 / 4] = k;
	key_tgt[0x44 / 4] = (uint32_t)key_ctrl;
	key_ready = 0;
	set_drop_target(k, (uint32_t)key_ctrl);
}
/* Sayfa yuklendi: baslangic yuvasini sec. 1: bu kareyi atla, Shell bir sonraki
 * karede simgeyi o yuvaya goturur */
static int key_pick(uint32_t page)
{
	if (key_ready || rd32(drop_target) != (uint32_t)key_tgt || !page_opened(page)) return 0;
	for (uint32_t k = 0; k < 10; k++)
		if (!rd32(page + 8 + 8 * k)) {
			key_tgt[0x20 / 4] = k;
			key_ready = 1;
			return 1;
		}
	return 0;
}

/* iconMove(sayfa, oge&, tutuldu, evre) -> surumenin gececegi sayfa ya da 0 */
static uint32_t move_hook(uint32_t page, uint32_t icon, uint32_t held, uint32_t phase)
{
	int guard = dragout_on && ho.on && !ho.inside && page == open_folder_now();
	if (guard && phase != 3 && phase != 4 && key_pick(page)) return 0;
	mv_icon = icon ? rd32(icon) : 0;
	mv_handoff = 0;
	/* evre 3/4: tuslarla bilerek cikis */
	if (guard && phase != 3 && phase != 4) *(uint32_t *)leave_time = 0;
	uint32_t r = ((fn4_t)TAI_NEXT(ref_move))(page, icon, held, phase);
	mv_icon = 0;
	if (mv_handoff) {
		mv_handoff = 0;
		uint32_t fc = open_folder_now();
		if (fc) {
			r = fc;
			/* Shell'in ana ekrandan klasore giriste yaptigi gibi */
			*(uint8_t *)entered_flag = 1;
			*(uint8_t *)opened_flag = 1;
			/* Tuslarla tasima: baslangic yuvasi birakma hedefinden okunur */
			if ((phase == 3 || phase == 4) && !rd32(drop_target))
				key_begin();
		}
	} else if (guard && page == open_folder_now() && rd32(page + 0x5c) != 0xFFFFFFFFu) {
		ho.inside = 1;
	}
	return r;
}

static int bytes_equal(const uint8_t *a, const uint8_t *b, int n);
static int page_index(uint32_t page);
typedef struct { uint32_t data, size, cap, alloc; } pvec_t;   /* paf::vector<int> */
#define KILL_MAX 32
/* src'nin sonuna v1 (ve n2 ise v2) eklenmis kopyasi */
static int vec_plus(pvec_t *v, uint32_t *buf, uint32_t src, uint32_t v1, int n2, uint32_t v2)
{
	uint32_t d = rd32(src), n = rd32(src + 4);
	if (!ptr_ok(d) || !n || n > KILL_MAX - 2 || !span_ok(d,4*n)) return 0;
	for (uint32_t i = 0; i < n; i++) buf[i] = rd32(d + 4 * i);
	buf[n++] = v1;
	if (n2) buf[n++] = v2;
	v->data = (uint32_t)buf; v->size = n; v->cap = n; v->alloc = rd32(src + 12);
	return 1;
}
/* Klasorun listesinde yalnizca rec'in titleId'si mi var? */
static int list_only(uint32_t folder, uint32_t rec)
{
	uint32_t fi = fi_of(folder), tid = tid_of(rec);
	if (!fi || !tid || rd32(fi + 0x10) != 1) return 0;
	uint32_t v = rd32(fi), n = rd32(fi + 4), len = rd32(rec + 0x2c), hit = 0;
	if (!ptr_ok(v) || n > 64 || !span_ok(v,n*12) || len>64 || !span_ok(tid,len)) return 0;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t p = rd32(v + 12 * i), l = rd32(v + 12 * i + 4);
		if (l == 0) continue;
		if (hit || l != len || !span_ok(p,len) ||
		    !bytes_equal((const uint8_t *)p, (const uint8_t *)tid, (int)len)) return 0;
		hit = 1;
	}
	return hit;
}
/* Ana ekran sayfasindaki oge yerinde mi? Sayfa numarasi, degilse -1 */
static int home_index(uint32_t item)
{
	uint32_t page = rd32(item + 0x14), slot = rd32(item + 0x20);
	if (!page || rd32(page + 4) != 0 || slot >= 10 || rd32(page + 8 + 8 * slot) != item) return -1;
	return page_index(page);
}
/* Satirlarda (sayfa, yuva) geciyor mu? */
static int rows_have(uint32_t pages, uint32_t slots, uint32_t page, uint32_t slot)
{
	uint32_t p = rd32(pages), q = rd32(slots), n = rd32(pages + 4);
	if (!n || n > KILL_MAX-2 || !ptr_ok(p) || !ptr_ok(q) || !span_ok(p,n*4) || !span_ok(q,n*4)) return 1;
	for (uint32_t i = 0; i < n; i++)
		if (rd32(p + 4 * i) == page && rd32(q + 4 * i) == slot) return 1;
	return 0;
}
/* Bosalan ust klasorun ana ekrandaki ogesini sil (Shell'in sirasiyla) */
static void outer_delete(uint32_t obj, uint32_t ctrl)
{
	uint32_t sp[2] = {obj, ctrl};
	ref_add(ctrl);
	shell_icon_remove((uint32_t)sp, 1);
	shell_icon_delete((uint32_t)sp, 0, 1);      /* sp'yi bosaltir */
}

/* applauncherSetPageLayoutJobStart: vektorleri kendi isine kopyalar */
static uint32_t layout_hook(uint32_t ret, uint32_t queue, uint32_t fp, uint32_t fs, uint32_t tp,
                            uint32_t ts, uint32_t removed, uint32_t run, uint32_t done, uint32_t ud)
{
	fn10_t next = (fn10_t)TAI_NEXT(ref_layout);
	uint32_t fi = kill_ctx.on ? rd32(kill_ctx.rec + 0x4c) : 0;
	uint32_t pfi = kill_ctx.on ? fi_of(kill_ctx.pobj) : 0;
	if (fi && pfi && !kill_ctx.done && rd32(fi + 0x10) == 0 && kill_ctx.slot < 10 &&
	    /* ust klasor aciksa ic klasorun ogesi yerinden oynamamis olmali */
	    (!kill_ctx.item || (rd32(kill_ctx.item + 0x14) == kill_ctx.page &&
	                        rd32(kill_ctx.item + 0x20) == kill_ctx.slot)) &&
	    rd32(fp + 4) == rd32(fs + 4) && rd32(fp + 4) == rd32(tp + 4) && rd32(fp + 4) == rd32(ts + 4)) {
		uint32_t b[4][KILL_MAX];
		pvec_t v[4];
		uint32_t pobj = kill_ctx.pobj, pid = rd32(pfi + 0x14), hs = rd32(pobj + 0x20);
		int hx = -1, ok = rd32(pfi + 0x10) >= 2;
		if (!ok && ptr_ok(kill_ctx.pctrl + 4) && open_folder_item() != pobj &&
		    list_only(pobj, kill_ctx.rec)) {
			/* Ust klasorde yalnizca bosalan ic klasor var: ikisi birden */
			hx = home_index(pobj);
			ok = hx >= 0 && !rows_have(fp, fs, (uint32_t)hx, hs) && !rows_have(tp, ts, (uint32_t)hx, hs) &&
			     !rows_have(fp, fs, pid, kill_ctx.slot) && !rows_have(tp, ts, pid, kill_ctx.slot);
		}
		if (ok && (int32_t)pid < 0 && !rows_have(fp,fs,pid,kill_ctx.slot) &&
		    !rows_have(tp,ts,pid,kill_ctx.slot) && vec_plus(&v[0], b[0], fp, pid, hx >= 0, (uint32_t)hx) &&
		    vec_plus(&v[1], b[1], fs, kill_ctx.slot, hx >= 0, hs) &&
		    vec_plus(&v[2], b[2], tp, 0xFFFFFFFFu, hx >= 0, 0xFFFFFFFFu) &&
		    vec_plus(&v[3], b[3], ts, 0xFFFFFFFFu, hx >= 0, 0xFFFFFFFFu)) {
			kill_ctx.done = 1;
			if (hx >= 0) {
				kill_ctx.outer = 1;
				outer_delete(pobj, kill_ctx.pctrl);
			}
			return next(ret, queue, (uint32_t)&v[0], (uint32_t)&v[1], (uint32_t)&v[2],
			            (uint32_t)&v[3], removed, run, done, ud);
		}
	}
	return next(ret, queue, fp, fs, tp, ts, removed, run, done, ud);
}

static void kill_begin(uint32_t rec, uint32_t pobj, uint32_t pctrl, uint32_t page, uint32_t slot, uint32_t item)
{
	kill_ctx.rec = rec; kill_ctx.pobj = pobj; kill_ctx.pctrl = pctrl; kill_ctx.page = page;
	kill_ctx.slot = slot; kill_ctx.item = item; kill_ctx.done = 0; kill_ctx.outer = 0; kill_ctx.on = 1;
}
static void list_remove(uint32_t folder, uint32_t rec)
{
	uint32_t tid = rec ? tid_of(rec) : 0;
	if (folder && tid) ((fn4_t)TAI_NEXT(ref_fldel))(folder, tid, 0, 0);
}

/* Ic klasordeki son uygulama silinirken (RemoveApp): Shell silinen klasoru
 * yalnizca ana ekranda arar. Ic klasoru ust klasorun listesinden de cikar ve
 * resmini yenile (app.db'den satiri Shell sildi).
 *
 * Let native unregister own the entire deletion. Moving an app before
 * unregister is not reversible if unregister fails or Shell exits. */
static fn5_t lsdb_move;
static void inner_removed(uint32_t inner, uint32_t pobj)
{
	uint32_t irec = rd32(inner + 0x34);
	list_remove(pobj, irec);
	request_capture(pobj);
}

static int page_opened(uint32_t page)
{
	uint32_t fn = rd32(rd32(page) + 0x24);
	return fn >= shell_seg0_lo && fn < shell_seg0_hi && (((fn1_t)fn)(page) & 0xff);
}
static int page_index(uint32_t page)
{
	uint32_t fn = rd32(rd32(page) + 0x1c);
	return fn >= shell_seg0_lo && fn < shell_seg0_hi ? (int)((fn1_t)fn)(page) : -1;
}

/* iconMoveEnd(sayfa, oge&) */
static uint32_t moveend_hook(uint32_t page, uint32_t icon, uint32_t a2, uint32_t a3)
{
	fn4_t next = (fn4_t)TAI_NEXT(ref_moveend);
	uint32_t obj = icon ? rd32(icon) : 0, r;
	if (!dragout_on || !obj) {
		r = next(page, icon, a2, a3);
	} else if (ho.on) {
		/* Ust klasore devredilmis surukleme birakildi */
		uint32_t fc = open_folder_now(), rec = rd32(obj + 0x34);
		uint32_t lo = rd32(ho.rec), hi = rd32(ho.rec + 4);
		uint32_t ni = page_find(fc, lo, hi);
		uint32_t tgt = rd32(drop_target), nictrl = ni ? rd32(ni + 0x44) : 0;
		if (tgt == (uint32_t)key_tgt) {
			/* Tuslarla cikildi, daha yerlesmeden birakildi: hedef yalnizca
			 * baslangic yuvasi icindi (move_hook) */
			*(uint32_t *)drop_target = 0;
			*(uint32_t *)(drop_target + 4) = 0;
			tgt = 0;
		}
		/* Yeniden acilan ust klasorun kaydi app.db'nin eski halinden geldi:
		 * uygulama ic klasorun listesinde duruyor, cikar */
		if (ni && rd32(ni + 0x34) != ho.rec) list_remove(ni, rec);
		int back = tgt && tgt == ni, reopen = 0;
		uint32_t on_page = page;
		if (!ho.inside && page == fc && !tgt && rd32(page + 0x5c) == 0xFFFFFFFFu &&
		    rd32(obj + 0x14) == 0 && parent_takes(ho.pobj, obj)) {
			/* Ust klasorun icine girmeden, kenarda birakildi */
			uint32_t hp = rd32(ho.pobj + 0x14);
			if (page_opened(page)) {
				uint32_t k = 0;
				while (k < 10 && rd32(page + 8 + 8 * k)) k++;
				if (k < 10) shell_put_icon(page, icon, k, 1, 1);
				if (k < 10 && rd32(obj + 0x14) == page) *(uint32_t *)(page + 0x5c) = k;
			} else if (cur_slot >= 0 && hslots[cur_slot].obj == ho.pobj && page_opened(hp)) {
				/* Icerigi daha yuklenmedi: "klasore atildi" yolu, sonra
				 * sayfayi guncel icerikle yeniden ac */
				set_drop_target(ho.pobj, ho.pctrl);
				*(uint32_t *)(hp + 0x5c) = 0;
				on_page = hp;
				reopen = 1;
			}
		}
		if (!back) kill_begin(ho.rec, ho.pobj, ho.pctrl, fc, ho.slot, ni);
		r = next(on_page, icon, a2, a3);
		kill_ctx.on = 0;
		uint32_t now = open_folder_now();
		int still = ni && now == fc && page_find(now, lo, hi) == ni;
		if (kill_ctx.done && kill_ctx.outer) {
			/* ikisi de silindi: yenilenecek bir sey kalmadi */
		} else if (kill_ctx.done && !back) {
			if (still && ptr_ok(nictrl + 4)) {
				uint32_t sp[2] = {ni, nictrl};
				ref_add(nictrl);
				shell_icon_remove((uint32_t)sp, 1);         /* ust listeden de cikarir */
				shell_icon_delete((uint32_t)sp, 0, 1);      /* sp'yi bosaltir */
			} else {
				list_remove(ho.pobj, ho.rec);
				request_capture(ho.pobj);
			}
		} else if (still) {
			request_capture(ni);
		} else if (!back) {
			pend_add_x((uint32_t)ho.item, ho.x);
			if (!now) pend_flush();
		}
		if (reopen && cur_slot >= 0 && hslots[cur_slot].obj == ho.pobj && open_folder_now() == fc) {
			in_internal = 1;
			((fn4_t)TAI_NEXT(ref_close))(0, 0, 0, 0);
			((fn4_t)TAI_NEXT(ref_open))((uint32_t)&hslots[cur_slot], 0, 0, 0);
			in_internal = 0;
		}
		kill_ctx.done = 0;
		ho_end();
	} else if (nest_depth > 0 && cur_slot >= 0 && nest_stack[nest_depth - 1] >= 0 &&
	           page == open_folder_now() && is_fake_item(hslots[cur_slot].obj) &&
	           rd32(page + 0x5c) == 0xFFFFFFFFu && rd32(obj + 0x14) == page &&
	           rd32(drop_target) == 0 &&
	           page_opened(page) &&
	           parent_takes(hslots[nest_stack[nest_depth - 1]].obj, obj)) {
		/* Ic klasorun disinda, beklemeden birakildi */
		uint32_t inner = hslots[cur_slot].obj, irec = rd32(inner + 0x34);
		uint32_t pobj = hslots[nest_stack[nest_depth - 1]].obj;
		uint32_t pctrl = hslots[nest_stack[nest_depth - 1]].ctrl;
		set_drop_target(pobj, pctrl);
		*(uint32_t *)(page + 0x5c) = rd32(obj + 0x20);
		kill_begin(irec, pobj, pctrl, 0, rd32(inner + 0x20), 0);
		r = next(page, icon, a2, a3);
		kill_ctx.on = 0;
		if (kill_ctx.done && !kill_ctx.outer) {
			/* Ic klasor bosaldi ve silindi: ust klasore don */
			kill_ctx.done = 0;
			list_remove(pobj, irec);
			skip_closing_capture = 1;
			close_hook(1, 0, 0, 0);
			skip_closing_capture = 0;
		}
	} else {
		r = next(page, icon, a2, a3);
	}
	/* Duzen isi kuyrukta. Acik ust klasordeki ic klasore uygulama atildiysa
	 * cizimi simdi iste: kapanisi bekleme. (Kapanistaki istek de kalir.) */
	uint32_t fc = open_folder_now();
	if (fc && nest_depth == 0)
		for (int k = 0; k < NPEND; k++)
			if (pend_used[k]) {
				uint32_t it = page_find(fc, rd32(pend_rec[k]), rd32(pend_rec[k] + 4));
				if (it) request_capture(it);
			}
	return r;
}

static uint32_t thumb_imm16(const uint8_t *p)
{
	uint16_t h1 = p[0] | (p[1] << 8), h2 = p[2] | (p[3] << 8);
	return ((h1 & 0xF) << 12) | (((h1 >> 10) & 1) << 11) | (((h2 >> 12) & 7) << 8) | (h2 & 0xFF);
}
static int thumb_bl_targets(const uint8_t *code, const uint8_t *target)
{
	uint16_t h1 = code[0] | (code[1] << 8);
	uint16_t h2 = code[2] | (code[3] << 8);
	if ((h1 & 0xF800u) != 0xF000u || (h2 & 0xD000u) != 0xD000u)
		return 0;
	uint32_t s = (h1 >> 10) & 1u;
	uint32_t j1 = (h2 >> 13) & 1u;
	uint32_t j2 = (h2 >> 11) & 1u;
	uint32_t i1 = (~(j1 ^ s)) & 1u;
	uint32_t i2 = (~(j2 ^ s)) & 1u;
	uint32_t imm25 = (s << 24) | (i1 << 23) | (i2 << 22) |
	                 ((h1 & 0x03FFu) << 12) | ((h2 & 0x07FFu) << 1);
	int32_t displacement = (int32_t)(imm25 << 7) >> 7;
	uint32_t destination = (uint32_t)code + 4u + (uint32_t)displacement;
	return destination == (uint32_t)target;
}
static int code_matches(const uint8_t *code, const uint8_t *expect, int len)
{
	int i = 0;
	while (i + 1 < len) {
		uint16_t hw = expect[i] | (expect[i + 1] << 8);
		int wide = (hw >> 11) == 0x1D || (hw >> 11) == 0x1E || (hw >> 11) == 0x1F;
		if (wide && ((hw & 0xFBF0) == 0xF240 || (hw & 0xFBF0) == 0xF2C0)) {
			if (i + 3 >= len) break;
			uint16_t c1 = code[i] | (code[i + 1] << 8);
			uint16_t e2 = expect[i + 2] | (expect[i + 3] << 8);
			uint16_t c2 = code[i + 2] | (code[i + 3] << 8);
			if ((c1 & 0xFBF0) != (hw & 0xFBF0) || (c2 & 0x0F00) != (e2 & 0x0F00))
				return 0;
			i += 4; continue;
		}
		int n = wide ? 4 : 2;
		for (int k = 0; k < n && i + k < len; k++)
			if (code[i + k] != expect[i + k]) return 0;
		i += n;
	}
	return 1;
}
static SceUID hook_at(tai_hook_ref_t *ref, SceUID modid, uint32_t off, const void *fn)
{
	tai_offset_args_t a;
	a.size = sizeof(a); a.modid = modid; a.segidx = 0; a.offset = off;
	a.thumb = 1; a.source = fn; a.source_size = 0;
	return taiHookFunctionOffsetForUser(ref, &a);
}
/* src adresindeki BL'yi hedefe cevirecek 4 bayt; menzil disiysa ya da hedef
 * Thumb degilse 0 */
static int thumb_bl_encode(uint8_t out[4], uint32_t src, uint32_t target)
{
	if ((src & 1u) || !(target & 1u)) return 0;
	int32_t d = (int32_t)((target & ~1u) - (src + 4u));
	if (d < -16777216 || d > 16777214) return 0;
	uint32_t v = (uint32_t)d;
	uint32_t s = (v >> 24) & 1u;
	uint32_t j1 = (~(((v >> 23) & 1u) ^ s)) & 1u;
	uint32_t j2 = (~(((v >> 22) & 1u) ^ s)) & 1u;
	uint16_t h1 = (uint16_t)(0xF000u | (s << 10) | ((v >> 12) & 0x3FFu));
	uint16_t h2 = (uint16_t)(0xD000u | (j1 << 13) | (j2 << 11) | ((v >> 1) & 0x7FFu));
	out[0] = (uint8_t)h1; out[1] = (uint8_t)(h1 >> 8);
	out[2] = (uint8_t)h2; out[3] = (uint8_t)(h2 >> 8);
	return 1;
}
/* off'taki BL'yi fn'e yonlendir */
static SceUID redirect_call(SceUID modid, const uint8_t *seg0, uint32_t off, const void *fn)
{
	static uint8_t bl[4];
	if (!thumb_bl_encode(bl, (uint32_t)seg0 + off, (uint32_t)fn)) return -1;
	tai_offset_args_t a;
	a.size = sizeof(a); a.modid = modid; a.segidx = 0; a.offset = off;
	a.thumb = 0; a.source = bl; a.source_size = sizeof(bl);
	return taiInjectDataForUser(&a);
}
static int bytes_equal(const uint8_t *a, const uint8_t *b, int n)
{ for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }

static int shell_profile_matches(const uint8_t *seg0, const shell_profile_t *p)
{
	return code_matches(seg0 + p->folder_open, EXPECT_OPEN, sizeof(EXPECT_OPEN)) &&
	       code_matches(seg0 + p->folder_close, EXPECT_CLOSE, sizeof(EXPECT_CLOSE)) &&
	       code_matches(seg0 + p->isfolder, EXPECT_ISFOLDER, sizeof(EXPECT_ISFOLDER)) &&
	       code_matches(seg0 + p->str_assign, EXPECT_STR_ASSIGN, sizeof(EXPECT_STR_ASSIGN)) &&
	       code_matches(seg0 + p->wstr_assign, EXPECT_WSTR_ASSIGN, sizeof(EXPECT_WSTR_ASSIGN));
}

static const shell_profile_t *shell_profile_find(const uint8_t *seg0,
		uint32_t seg0_size, uint32_t seg1_size)
{
	if (!seg0) return NULL;
	const shell_profile_t *found = NULL;
	for (unsigned i = 0; i < sizeof(shell_profiles) / sizeof(shell_profiles[0]); i++) {
		const shell_profile_t *p = &shell_profiles[i];
		if (p->seg0_size != seg0_size || p->seg1_size != seg1_size ||
		    !shell_profile_matches(seg0, p))
			continue;
		if (found) return NULL;
		found = p;
	}
	return found;
}

/* ===================================================================
 *  Klasor olusturulurken titleId atama
 * =================================================================== */
#define APP_DB_PATH "ur0:shell/db/app.db"
#define FLDR_MAX    100000

typedef uint32_t (*fn8_t)(uint32_t, uint32_t, uint32_t, uint32_t,
                          uint32_t, uint32_t, uint32_t, uint32_t);
static uint8_t fldr_used[FLDR_MAX / 8];
static int fldr_next = 1;

static void fldr_mark(int n)
{
	if (n > 0 && n < FLDR_MAX) fldr_used[n / 8] |= (uint8_t)(1u << (n % 8));
}

/* app.db'yi ham oku, icindeki tum "FLDRddddd" degerlerini isaretle.
 * Silinmis sayfalardaki eski degerler de sayilir: bu sadece daha temkinli. */
static int fldr_scan_appdb(void)
{
	static uint8_t buf[4096 + 8];
	SceUID fd = sceIoOpen(APP_DB_PATH, SCE_O_RDONLY, 0);
	if (fd < 0) return 0;
	SceIoStat side;
	uint8_t hdr[100], end[100];
	if (sceIoGetstat(APP_DB_PATH "-wal",&side)>=0 ||
	    sceIoRead(fd,hdr,sizeof(hdr))!=sizeof(hdr) ||
	    !bytes_equal(hdr,(const uint8_t *)"SQLite format 3",16) ||
	    sceIoLseek(fd,0,SCE_SEEK_SET)!=0) {
		sceIoClose(fd);
		return 0;
	}
	int keep = 0, ok = 0;
	for (;;) {
		int n = sceIoRead(fd, buf + keep, 4096);
		if (n <= 0) {
			ok = n==0 && sceIoLseek(fd,0,SCE_SEEK_SET)==0 &&
			     sceIoRead(fd,end,sizeof(end))==sizeof(end) && bytes_equal(hdr,end,sizeof(end));
			break;
		}
		int len = keep + n;
		for (int i = 0; i + 9 <= len; i++) {
			if (buf[i] != 'F' || buf[i+1] != 'L' || buf[i+2] != 'D' || buf[i+3] != 'R') continue;
			int v = 0, ok = 1;
			for (int k = 4; k < 9; k++) {
				if (buf[i+k] < '0' || buf[i+k] > '9') { ok = 0; break; }
				v = v * 10 + (buf[i+k] - '0');
			}
			if (ok) fldr_mark(v);
		}
		/* sinira denk gelen eslesme icin son 8 bayti tasi */
		keep = len < 8 ? len : 8;
		for (int i = 0; i < keep; i++) buf[i] = buf[len - keep + i];
	}
	return sceIoClose(fd)>=0 && ok;
}
static int fldr_alloc(char out[10])
{
	while (fldr_next < FLDR_MAX && (fldr_used[fldr_next / 8] & (1u << (fldr_next % 8))))
		fldr_next++;
	if (fldr_next >= FLDR_MAX) return -1;
	int v = fldr_next;
	fldr_mark(v);
	out[0]='F'; out[1]='L'; out[2]='D'; out[3]='R';
	for (int p = 8; p >= 4; p--) { out[p] = (char)('0' + (v % 10)); v /= 10; }
	out[9] = 0;
	return 0;
}

/* ===================================================================
 *  Klasorun icinde yeni klasor (1.1.0)
 *
 *  Simge menusundeki "Klasor Olustur" yalnizca ana ekran sayfalarinda cikar:
 *  menu isi kurucusu (0xD4218) ve secim (0xD479C) sayfa turune bakar.
 *  MakeFolder'in (0xD2C58) kendisi her sayfada calisir, ama sayfa numarasini
 *  ana ekran sayfasinin alanindan okur ve SceLsdb klasor icindeki (negatif)
 *  sayfa numarasini kabul etmez. Bu yuzden is parcaciginda:
 *    1) uygulama, ana ekrandaki bir simgeyle yer degistirir,
 *    2) klasor orada, Shell'in kendi cagrisiyla olusturulur,
 *    3) klasor ile simge yeniden yer degistirir.
 *  Yer degistirme SceLsdb'de tek islemdir. Yarida kesilirse iki simge yer
 *  degistirmis kalir; hicbir satir silinmez, ust klasor hic bosalmaz.
 *  Kapatmak icin: ux0:data/nestfolder/nonewfolder
 * =================================================================== */
typedef uint32_t (*fn6_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static int newfolder_on;
static int mk_busy; /* A single callback slot means only one nested job may be pending. */
static uint32_t shell_mkfolder;       /* MakeFolder(sayfa, oge&) */
static fn6_t lsdb_create;             /* (istemci, sayfa, kayit&, klasor&, resim, boyut) */

#define NMK 1
typedef struct { volatile int on; int folder, hpage; uint32_t slot, hslot, alloc; } mk_t;
static mk_t mk[NMK];
static struct { int on; uint32_t page, outer, cb, app_rec; mk_t job; } mf;

/* Yer degistirilecek ana ekran simgesi: ust klasorden baska herhangi biri,
 * tercihen uygulama. Once ust klasorun kendi sayfasi. */
static int home_partner(uint32_t outer, int *hpage, uint32_t *hslot)
{
	uint32_t g = rd32(shell_seg1 + shell_profile->seg1_g);
	uint32_t tabs = rd32(g + 0x2c), n = rd32(g + 0x30);
	if (!tabs || n > 64) return 0;
	for (int pass = 0; pass < 2; pass++)
		for (uint32_t i = 0; i <= n; i++) {
			uint32_t t = i ? rd32(tabs + 4 * (i - 1)) : 0;
			uint32_t pg = i ? (t ? t - 0x68 : 0) : rd32(outer + 0x14);
			if (!pg || rd32(pg + 4) != 0) continue;
			for (uint32_t k = 0; k < 10; k++) {
				uint32_t it = rd32(pg + 8 + 8 * k), rec = it ? rd32(it + 0x34) : 0;
				if (!rec || it == outer || rd32(it + 0x14) != pg) continue;
				if (!pass && rd32(rec + 0x24) == 5) continue;
				int x = page_index(pg);
				if (x < 0) continue;
				*hpage = x; *hslot = k;
				return 1;
			}
		}
	return 0;
}

/* Bu simgeden, acik ust klasorun icinde klasor olusturulabilir mi? */
static int can_make_here(uint32_t item)
{
	uint32_t page = item ? rd32(item + 0x14) : 0, rec = item ? rd32(item + 0x34) : 0;
	uint32_t outer = open_folder_item();
	int hp; uint32_t hs;
	if (!__atomic_load_n(&newfolder_on,__ATOMIC_ACQUIRE) || __atomic_load_n(&mk[0].on,__ATOMIC_ACQUIRE) || __atomic_load_n(&mk_busy,__ATOMIC_ACQUIRE) || fldr_next>=FLDR_MAX || !page || !rec || page != open_folder_now() || rd32(page + 4) != 2) return 0;
	if (nest_depth != 0 || !outer || is_fake_item(outer) || !fi_of(outer)) return 0;
	if (rd32(rec + 0x24) == 5 || !tid_of(rec) || rd32(item + 0x20) >= 10) return 0;
	return home_partner(outer, &hp, &hs);
}

/* DispInfomationDialogJob(is, oge&, menu): +0x30 = "Klasor Olustur" var */
static uint32_t menuctor_hook(uint32_t job, uint32_t icon, uint32_t menu, uint32_t a3)
{
	uint32_t item = icon ? rd32(icon) : 0;
	uint32_t r = ((fn4_t)TAI_NEXT(ref_menuctor))(job, icon, menu, a3);
	if (job && can_make_here(item)) *(uint8_t *)(job + 0x30) = 1;
	return r;
}

/* Is bitti (ana is parcacigi). Shell yeni klasoru yalnizca ana ekranda
 * arar; acik klasordeki ogenin resmini biz yukletiriz. */
static uint32_t mkdone(uint32_t job, uint32_t arg)
{
	uint32_t rec = rd32(job + 0x50);
	uint32_t r = mf.cb ? ((fn2_t)mf.cb)(job, arg) : 0;
	uint32_t fc = open_folder_now(), outer = open_folder_item();
	__atomic_store_n(&mk_busy,0,__ATOMIC_RELEASE);
	if (rec && fc && nest_depth == 0)
		for (int i = 0; i < 10; i++) {
			uint32_t it = rd32(fc + 8 + 8 * i);
			if (it && rd32(it + 0x34) == rec) {
				in_reload = 1;
				((fn4_t)TAI_NEXT(ref_reload))(it, 1, 0, 0);
				in_reload = 0;
				if (outer && !is_fake_item(outer)) request_capture(outer);
				break;
			}
		}
	return r;
}

/* Menu seciminin MakeFolder cagrisi buraya gelir (BL yonlendirmesi) */
__attribute__((target("thumb"), noinline))
static uint32_t mkfolder_call(uint32_t page, uint32_t icon)
{
	uint32_t item = icon ? rd32(icon) : 0, r;
	fn2_t make = (fn2_t)shell_mkfolder;
	if (rd32(page + 4) == 0) return make(page, icon);
	if (!can_make_here(item) || mf.on || page != rd32(item+0x14)) return 0;
	sceClibMemset(&mf.job, 0, sizeof(mf.job));
	mf.page = page;
	mf.outer = open_folder_item();
	mf.app_rec = rd32(item + 0x34);
	mf.job.folder = (int)rd32(fi_of(mf.outer) + 0x14);
	mf.job.slot = rd32(item + 0x20);
	mf.job.alloc = rd32(fi_of(mf.outer) + 0xc);
	if (mf.job.folder >= 0 || !home_partner(mf.outer, &mf.job.hpage, &mf.job.hslot)) return 0;
	mf.on = 1;
	r = make(page, icon);
	mf.on = 0;
	return r;
}

static uint32_t swap_icons(uint32_t client, const mk_t *m)
{
	uint32_t a[4][2] = {
		{(uint32_t)m->folder, (uint32_t)m->hpage}, {m->slot, m->hslot},
		{(uint32_t)m->hpage, (uint32_t)m->folder}, {m->hslot, m->slot},
	};
	pvec_t v[4];
	for (int i = 0; i < 4; i++) {
		v[i].data = (uint32_t)a[i]; v[i].size = 2; v[i].cap = 2; v[i].alloc = m->alloc;
	}
	return lsdb_move(client, (uint32_t)&v[0], (uint32_t)&v[1], (uint32_t)&v[2], (uint32_t)&v[3]);
}

/* CreateNewFolderJob::Run'in SceLsdb cagrisi (is parcacigi, BL yonlendirmesi) */
__attribute__((target("thumb"), noinline))
static uint32_t dbcreate_call(uint32_t client, uint32_t page, uint32_t icon, uint32_t folder,
                              uint32_t image, uint32_t size)
{
	if ((int)page >= 0) return lsdb_create(client, page, icon, folder, image, size);
	uint32_t rec = rd32(folder);
	mk_t *m = 0;
	for (int i = 0; i < NMK; i++)
		if (__atomic_load_n(&mk[i].on,__ATOMIC_ACQUIRE) && mk[i].folder == (int)page && rec && rd32(rec + 8) == mk[i].slot) { m = &mk[i]; break; }
	if (!m) return lsdb_create(client, page, icon, folder, image, size);
	uint32_t r = swap_icons(client, m), step = 1;
	if (r == 0) {
		step = 2;
		*(uint32_t *)(rec + 8) = m->hslot;
		r = lsdb_create(client, (uint32_t)m->hpage, icon, folder, image, size);
		*(uint32_t *)(rec + 8) = m->slot;
		uint32_t r2 = swap_icons(client, m);      /* basarisizsa da simgeler geri doner */
		if (r2 != 0) { r = r2; step = 3; }
	}
	if (r) nest_log("[tid] folder inside folder failed at step %u: 0x%08X", (unsigned)step, (unsigned)r);
	if (step==3) __atomic_store_n(&newfolder_on,0,__ATOMIC_RELEASE);
	__atomic_store_n(&m->on,0,__ATOMIC_RELEASE);
	return r;
}

/* r0..r3 + 4 yigin argumani. s0 = &shared_ptr<kayit> */
static uint32_t mkjob_hook(uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3,
                           uint32_t s0, uint32_t s1, uint32_t s2, uint32_t s3)
{
	uint32_t rec = rd32(s0);
	if (rec && shell_str_assign &&
	    rd32(rec + 0x24) == 5 && rd32(rec + 0x34) == 7 &&   /* klasor kaydi */
	    rd32(rec + 0x2c) == 0) {                             /* titleId bos */
		char tid[10];
		if (fldr_alloc(tid) == 0) {
			shell_str_assign(rec + 0x28, tid, 9);
			nest_log("[tid] new folder -> %s", tid);
		} else {
			nest_log("[tid] no free FLDR number left");
		}
	}
	if (mf.on && rec && tid_of(rec) && rd32(rec+0x24)==5 && rd32(rec+0x34)==7 &&
	    !__atomic_load_n(&mk[0].on,__ATOMIC_ACQUIRE) &&
	    !__atomic_exchange_n(&mk_busy,1,__ATOMIC_ACQ_REL)) {
		mk[0] = mf.job;
		__atomic_store_n(&mk[0].on,1,__ATOMIC_RELEASE);
		r2 = (uint32_t)mf.job.folder;
		/* Ust klasorun listesi: uygulama cikti, yeni klasor girdi */
		list_remove(mf.outer, mf.app_rec);
		if (tid_of(rec)) ((fn4_t)TAI_NEXT(ref_fladd))(mf.outer, tid_of(rec), 0, 0);
		mf.cb = s2;
		s2 = (uint32_t)mkdone;
	}
	return ((fn8_t)TAI_NEXT(ref_mkjob))(r0, r1, r2, r3, s0, s1, s2, s3);
}

/* ===================================================================
 *  setup / module_start / module_stop
 * =================================================================== */
static void install_dragout(SceUID modid, const uint8_t *seg0, const shell_profile_t *p);
static void install_newfolder(SceUID modid, const uint8_t *seg0, const shell_profile_t *p);
static void install_ring(SceUID modid, const uint8_t *seg0);
static void install_hooks(void)
{
	tai_module_info_t ti;
	ti.size = sizeof(ti);
	if (taiGetModuleInfo("SceShell", &ti) < 0) {
		nest_log("[nest] taiGetModuleInfo(SceShell) FAIL");
		return;
	}
	SceKernelModuleInfo mi;
	sceClibMemset(&mi, 0, sizeof(mi));
	mi.size = sizeof(mi);
	if (sceKernelGetModuleInfo(ti.modid, &mi) < 0) {
		nest_log("[nest] sceKernelGetModuleInfo FAIL");
		return;
	}
	if (!mi.segments[1].vaddr) return;
	const uint8_t *seg0 = mi.segments[0].vaddr;
	shell_profile = shell_profile_find(seg0, mi.segments[0].memsz, mi.segments[1].memsz);
	if (!shell_profile) {
		nest_log("[nest] unsupported SceShell (seg0=0x%08X seg1=0x%08X), no hooks",
		         (unsigned)mi.segments[0].memsz, (unsigned)mi.segments[1].memsz);
		return;
	}
	const shell_profile_t *p = shell_profile;
	nest_log("[nest] SceShell profile: %s", p->name);

	shell_seg1 = (uint32_t)mi.segments[1].vaddr;
	shell_seg0_lo = (uint32_t)seg0;
	shell_seg0_hi = (uint32_t)seg0 + mi.segments[0].memsz;

	if (code_matches(seg0 + p->wstr_assign, EXPECT_WSTR_ASSIGN, sizeof(EXPECT_WSTR_ASSIGN))) {
		const uint8_t *m = seg0 + p->wstr_assign + 10;
		paf_wempty = thumb_imm16(m) | (thumb_imm16(m + 6) << 16);
		shell_wstr_assign = (wstr_assign_t)((uint32_t)seg0 + p->wstr_assign + 1);
	} else {
		nest_log("[nest] wstring assign signature mismatch, copied items stay untitled");
	}
	if (code_matches(seg0 + p->folder_open, EXPECT_OPEN, sizeof(EXPECT_OPEN)) &&
	    code_matches(seg0 + p->folder_close, EXPECT_CLOSE, sizeof(EXPECT_CLOSE))) {
		uid_close = hook_at(&ref_close, ti.modid, p->folder_close, (const void *)close_hook);
		if (uid_close >= 0) {
			uid_open = hook_at(&ref_open, ti.modid, p->folder_open, (const void *)open_hook);
			if (uid_open < 0 && taiHookRelease(uid_close,ref_close)>=0) {
				uid_close = -1;
			}
		}
	} else {
		nest_log("[nest] folder open/close signature mismatch");
	}
	if (uid_open < 0 || uid_close < 0) {
		nest_log("[nest] navigation unavailable, skipping dependent hooks");
		return;
	}
	if (code_matches(seg0 + p->fl_add, EXPECT_FL_ADD, sizeof(EXPECT_FL_ADD)) &&
	    code_matches(seg0 + p->fl_del, EXPECT_FL_DEL, sizeof(EXPECT_FL_DEL))) {
		uid_fladd = hook_at(&ref_fladd, ti.modid, p->fl_add, (const void *)fladd_hook);
		uid_fldel = hook_at(&ref_fldel, ti.modid, p->fl_del, (const void *)fldel_hook);
	} else {
		nest_log("[nest] folder list signature mismatch");
	}
	if (uid_fladd < 0 || uid_fldel < 0) {
		if (uid_fladd >= 0 && taiHookRelease(uid_fladd,ref_fladd)>=0) uid_fladd=-1;
		if (uid_fldel >= 0 && taiHookRelease(uid_fldel,ref_fldel)>=0) uid_fldel=-1;
		return;
	}
	if (uid_open >= 0 && uid_close >= 0 && uid_fladd >= 0 && uid_fldel >= 0 &&
	    thumb_bl_targets(seg0 + p->gate1, seg0 + p->isfolder) &&
	    thumb_bl_targets(seg0 + p->gate2, seg0 + p->isfolder) &&
	    code_matches(seg0 + p->isfolder, EXPECT_ISFOLDER, sizeof(EXPECT_ISFOLDER))) {
		gate1_ret = ((uint32_t)seg0 + p->gate1 + 4) | 1u;
		gate2_ret = ((uint32_t)seg0 + p->gate2 + 4) | 1u;
		uid_isfolder = hook_at(&ref_isfolder, ti.modid, p->isfolder, (const void *)isfolder_hook);
	} else {
		nest_log("[nest] drop check signature mismatch");
	}
	if (code_matches(seg0 + p->iconcapture, EXPECT_ICONCAPTURE, sizeof(EXPECT_ICONCAPTURE))) {
		uid_capture = hook_at(&ref_capture, ti.modid, p->iconcapture, (const void *)capture_hook);
	} else {
		nest_log("[nest] icon capture signature mismatch");
	}
	if (uid_capture >= 0 &&
	    code_matches(seg0 + p->reload, EXPECT_RELOAD, sizeof(EXPECT_RELOAD)) &&
	    code_matches(seg0 + p->capfin, EXPECT_CAPFIN, sizeof(EXPECT_CAPFIN))) {
		uid_reload = hook_at(&ref_reload, ti.modid, p->reload, (const void *)reload_hook);
		if (uid_reload >= 0) {
			uid_capfin = hook_at(&ref_capfin, ti.modid, p->capfin, (const void *)capfin_hook);
			if (uid_capfin < 0 && taiHookRelease(uid_reload,ref_reload)>=0) {
				uid_reload = -1;
			}
		}
	} else {
		nest_log("[nest] icon refresh signature mismatch");
	}
	{
		SceIoStat st;
		int sig = uid_capture >= 0 && shell_str_assign == 0 &&
		          code_matches(seg0 + p->str_assign, EXPECT_STR_ASSIGN, sizeof(EXPECT_STR_ASSIGN));
		if (sig)
			shell_str_assign = (str_assign_t)((uint32_t)seg0 + p->str_assign + 1);
		sig = uid_capture >= 0 && shell_str_assign &&
		      /* ilk 4 bayt baska bir eklentinin dali olabilir: govdeyi karsilastir */
		      code_matches(seg0 + p->imgget + 4, EXPECT_IMGGET + 4, sizeof(EXPECT_IMGGET) - 4) &&
		      p->cap_child_ret == p->cap_call + sizeof(EXPECT_CAP_CALL) &&
		      thumb_bl_targets(seg0 + p->cap_child_ret - 4, seg0 + p->imgget) &&
		      bytes_equal(seg0 + p->cap_call, EXPECT_CAP_CALL, sizeof(EXPECT_CAP_CALL)) &&
		      bytes_equal(seg0 + p->cap_pos, EXPECT_CAP_POS, sizeof(EXPECT_CAP_POS)) &&
		      bytes_equal(seg0 + p->cap_list, EXPECT_CAP_LIST, sizeof(EXPECT_CAP_LIST)) &&
		      code_matches(seg0 + p->fldr_param, EXPECT_FLDR_PARAM, sizeof(EXPECT_FLDR_PARAM));
		if (!sig) {
			nest_log("[nest] sub-folder icon signature mismatch");
		} else if (sceIoGetstat(NEST_DATA_DIR "/nosubicon", &st) >= 0) {
			nest_log("[nest] nosubicon file found, sub-folder icons off");
		} else {
			const uint8_t *m = seg0 + p->fldr_param;
			fldr_loader = thumb_imm16(m) | (thumb_imm16(m + 8) << 16);
			paf_sempty = thumb_imm16(m + 4) | (thumb_imm16(m + 14) << 16);
			int entry_ok = bytes_equal(seg0 + p->imgget, EXPECT_IMGGET, 4);
			if (!entry_ok)
				nest_log("[nest] icon loader already patched by another plugin (livearea_nolimits?), sharing it");
			imgget_direct = (fn5_t)(((uint32_t)seg0 + p->imgget) | 1u);
			subicon_on = 1;
			uid_capcall = redirect_call(ti.modid, seg0, p->cap_child_ret - 4, (const void *)capcall_hook);
			if (uid_capcall < 0) {
				nest_log("[nest] icon call redirect failed: 0x%08X", (unsigned)uid_capcall);
				if (entry_ok)
					uid_imgget = hook_at(&ref_imgget, ti.modid, p->imgget, (const void *)imgget_hook);
			}
			subicon_on = uid_capcall >= 0 || uid_imgget >= 0;
		}
	}
	if (code_matches(seg0 + p->mkfolderjob, EXPECT_MKFOLDERJOB, sizeof(EXPECT_MKFOLDERJOB)) &&
	    code_matches(seg0 + p->str_assign, EXPECT_STR_ASSIGN, sizeof(EXPECT_STR_ASSIGN))) {
		if (!fldr_scan_appdb()) { nest_log("[tid] incomplete app.db scan, no new IDs"); return; }
		shell_str_assign = (str_assign_t)((uint32_t)seg0 + p->str_assign + 1);
		uid_mkjob = hook_at(&ref_mkjob, ti.modid, p->mkfolderjob, (const void *)mkjob_hook);
	} else {
		nest_log("[tid] new folder signature mismatch");
	}
	install_dragout(ti.modid, seg0, p);
	find_remove_close(seg0, p);
	install_newfolder(ti.modid, seg0, p);
	install_ring(ti.modid, seg0);
	nest_log("[nest] hooks: folder=%s list=%s drop=%s icon=%s refresh=%s subicon=%s titleId=%s dragout=%s newfolder=%s ring=%s",
	         uid_open >= 0 ? "ok" : "-", uid_fladd >= 0 && uid_fldel >= 0 ? "ok" : "-",
	         uid_isfolder >= 0 ? "ok" : "-", uid_capture >= 0 ? "ok" : "-",
	         uid_capfin >= 0 ? "ok" : "-", uid_capcall >= 0 ? "ok" : uid_imgget >= 0 ? "entry" : "-", uid_mkjob >= 0 ? "ok" : "-",
	         dragout_on ? "ok" : "-", newfolder_on ? "ok" : "-", uid_ring >= 0 ? "ok" : "-");
}

/* Ic klasorden disari surukleme: adresler 3.65'ten; her biri imza ve BL
 * hedefiyle dogrulanir, biri bile tutmazsa ozellik kapali kalir. */
static void install_dragout(SceUID modid, const uint8_t *seg0, const shell_profile_t *p)
{
	enum { MOVE = 0xB551E, MOVEEND = 0xB6D62, LEAVE = 0xB5E40, SETTGT = 0xB519E, LAYOUT = 0x1C53DA,
	       LAYOUT_CALL = 0xB7C30, CANADD = 0xD1738, CANADD_CALL = 0xB768E, REMOVE = 0xB4408,
	       REMOVE_CALL = 0xB5D16, DELETE = 0xCFE1C, DELETE_CALL = 0xB5EC6,
	       TIMES = 0xB5F5C, PUT = 0xB471A, PUT_CALL = 0xB73A8 };
	static const uint8_t X_TIMES[] = {0x41,0xf2,0x74,0x62,0xdd,0xe9,0x6a,0x91,0x42,0xf2,0x52,0x60,0xc8,0xf2,0x60,0x12,
	                                  0xdd,0xf8,0xb0,0xa1,0xc8,0xf2,0x61,0x10,0x11,0x60,0x00,0x78,0x28,0xb9,0x42,0xf2,
	                                  0x51,0x60,0xc8,0xf2,0x61,0x10,0x80,0xf8,0x00,0xa0};
	static const uint8_t X_MOVE[] = {0x2d,0xe9,0xf0,0x4f,0x2d,0xed,0x10,0x8a,0xf9,0xb0,0x80,0x46};
	static const uint8_t X_END[] = {0x2d,0xe9,0xf0,0x4f,0x2d,0xed,0x08,0x8a,0xed,0xb0};
	static const uint8_t X_TGT[] = {0xd9,0xf8,0x00,0x40,0x42,0xf2,0x64,0x60,0xc8,0xf2,0x61,0x10,0x01,0x68};
	static const uint8_t X_LAYOUT[] = {0x2d,0xe9,0xf0,0x4f,0x87,0xb0,0x06,0x91,0x10,0x99,0x04,0x91};
	static const uint8_t X_CANADD[] = {0x2d,0xe9,0xf0,0x41,0x44,0x6b,0x0d,0x1c,0x3c,0xb1,0x60,0x6a,0x05,0x28};
	static const uint8_t X_REMOVE[] = {0x2d,0xe9,0xf0,0x41,0x06,0x1c,0x33,0x68,0xc9,0xb2,0x5a,0x69};
	static const uint8_t X_DELETE[] = {0x2d,0xe9,0xf0,0x41,0x84,0xb0};
	SceIoStat st;
	if (uid_open < 0 || uid_fldel < 0 || uid_isfolder < 0 || uid_capture < 0) return;
	if (sceIoGetstat(NEST_DATA_DIR "/nodragout", &st) >= 0) {
		nest_log("[nest] nodragout file found, dragging out goes to the home screen");
		return;
	}
	if (shell_seg0_hi - shell_seg0_lo < LAYOUT + 0x100 ||
	    !code_matches(seg0 + MOVE, X_MOVE, sizeof(X_MOVE)) ||
	    !code_matches(seg0 + MOVEEND, X_END, sizeof(X_END)) ||
	    !code_matches(seg0 + SETTGT + 0x16, X_TGT, sizeof(X_TGT)) ||
	    !code_matches(seg0 + LAYOUT, X_LAYOUT, sizeof(X_LAYOUT)) ||
	    !code_matches(seg0 + CANADD, X_CANADD, sizeof(X_CANADD)) ||
	    !code_matches(seg0 + REMOVE, X_REMOVE, sizeof(X_REMOVE)) ||
	    !code_matches(seg0 + DELETE, X_DELETE, sizeof(X_DELETE)) ||
	    !code_matches(seg0 + TIMES, X_TIMES, sizeof(X_TIMES)) ||
	    !thumb_bl_targets(seg0 + PUT_CALL, seg0 + PUT) ||
	    !thumb_bl_targets(seg0 + LEAVE, seg0 + p->folder_close) ||
	    !thumb_bl_targets(seg0 + LAYOUT_CALL, seg0 + LAYOUT) ||
	    !thumb_bl_targets(seg0 + CANADD_CALL, seg0 + CANADD) ||
	    !thumb_bl_targets(seg0 + REMOVE_CALL, seg0 + REMOVE) ||
	    !thumb_bl_targets(seg0 + DELETE_CALL, seg0 + DELETE)) {
		nest_log("[nest] drag-out signature mismatch, dragging out goes to the home screen");
		return;
	}
	const uint8_t *m = seg0 + SETTGT + 0x1A;
	drop_target = thumb_imm16(m) | (thumb_imm16(m + 4) << 16);
	m = seg0 + TIMES;
	leave_time = thumb_imm16(m) | (thumb_imm16(m + 12) << 16);
	opened_flag = thumb_imm16(m + 8) | (thumb_imm16(m + 20) << 16);
	entered_flag = thumb_imm16(m + 30) | (thumb_imm16(m + 34) << 16);
	if (!ptr_ok(drop_target) || !ptr_ok(leave_time) ||
	    !span_ok(entered_flag,1) || !span_ok(opened_flag,1)) return;
	shell_put_icon = (fn5_t)((uint32_t)seg0 + PUT + 1);
	leave_ret = ((uint32_t)seg0 + LEAVE + 4) | 1u;
	shell_can_add = (fn2_t)((uint32_t)seg0 + CANADD + 1);
	shell_icon_remove = (fn2_t)((uint32_t)seg0 + REMOVE + 1);
	shell_icon_delete = (fn3_t)((uint32_t)seg0 + DELETE + 1);
	uid_layout = hook_at(&ref_layout, modid, LAYOUT, (const void *)layout_hook);
	if (uid_layout >= 0) uid_moveend = hook_at(&ref_moveend, modid, MOVEEND, (const void *)moveend_hook);
	if (uid_moveend >= 0) uid_move = hook_at(&ref_move, modid, MOVE, (const void *)move_hook);
	dragout_on = uid_move >= 0;
	if (!dragout_on) {
		if (uid_moveend>=0 && taiHookRelease(uid_moveend,ref_moveend)>=0) uid_moveend=-1;
		if (uid_layout>=0 && taiHookRelease(uid_layout,ref_layout)>=0) uid_layout=-1;
	}
}

/* RemoveApp'in "klasorun son uygulamasi silindi, sayfasini kapat" cagrisi.
 * Kanca degil: yalnizca close_hook'un donus adresini tanimasi icin. */
static void find_remove_close(const uint8_t *seg0, const shell_profile_t *p)
{
	/* ldr r1,[r1,#0xfc]; cbz; ldr r1,[r1,#0x68]; cmp r1,r0; bne; movs r0,#0; bl close */
	static const uint8_t X_RM[] = {0xd1,0xf8,0xfc,0x10,0x31,0xb1,0x89,0x6e,0x81,0x42,0x03,0xd1,0x00,0x20};
	uint32_t call = 0xAEF8E + p->isfolder - 0xCF74C;
	if (uid_close < 0 || uid_fldel < 0 || uid_capture < 0 || call < sizeof(X_RM) || call > p->seg0_size-4) return;
	if (code_matches(seg0 + call - sizeof(X_RM), X_RM, sizeof(X_RM)) &&
	    thumb_bl_targets(seg0 + call, seg0 + p->folder_close))
		remove_close_ret = ((uint32_t)seg0 + call + 4) | 1u;
}

static uint32_t thumb_blx_target(const uint8_t *code)
{
	uint16_t h1 = code[0] | (code[1] << 8), h2 = code[2] | (code[3] << 8);
	if ((h1 & 0xF800u) != 0xF000u || (h2 & 0xD001u) != 0xC000u) return 0;
	uint32_t s = (h1 >> 10) & 1u, i1 = (~(((h2 >> 13) & 1u) ^ s)) & 1u, i2 = (~(((h2 >> 11) & 1u) ^ s)) & 1u;
	uint32_t v = (s << 24) | (i1 << 23) | (i2 << 22) | ((h1 & 0x3FFu) << 12) | ((h2 & 0x7FEu) << 1);
	return (((uint32_t)code + 4u) & ~3u) + (uint32_t)((int32_t)(v << 7) >> 7);
}

/* MoveIcons cagrisi (SetPageLayoutJob::Run); dogrulanamazsa 0 */
static uint32_t find_lsdb_move(const uint8_t *seg0)
{
	enum { MV_PRE = 0x1C577C, MV_CALL = 0x1C578A };
	static const uint8_t X_MV[] = {0x0b,0xf1,0x2c,0x01,0x00,0x92,0x0b,0xf1,0x3c,0x02,0x0b,0xf1,0x4c,0x03};
	if (shell_seg0_hi - shell_seg0_lo < MV_CALL + 4 || !bytes_equal(seg0 + MV_PRE, X_MV, sizeof(X_MV))) return 0;
	uint32_t move = thumb_blx_target(seg0 + MV_CALL);
	return move >= shell_seg0_lo && move < shell_seg0_hi ? move : 0;
}

/* RemoveApp'in app.db'den silme cagrisi: yalnizca ust klasor de bosalacaksa
 * araya girilir (collapse_inner) */
static void install_newfolder(SceUID modid, const uint8_t *seg0, const shell_profile_t *p)
{
	enum { CTOR = 0xD4218, CTOR_END = 0xD4274, SEL = 0xD4792, MAKE_CALL = 0xD47A2, MAKE = 0xD2C58,
	       JOB_CALL = 0xD2F0E, DB_PRE = 0x1C6E0C, DB_CALL = 0x1C6E1A,
	       DONE = 0xD1FF6 };
	static const uint8_t X_CTOR[] = {0x70,0xb5,0x4a,0xf2,0x1c,0x53,0x0e,0x1c,0x19,0x1c,0x15,0x1c,0x04,0x1c};
	static const uint8_t X_CTOR_END[] = {0x2a,0xb1,0x50,0x69,0x41,0x68,0x11,0xb9,0x01,0x20,0x84,0xf8,0x30,0x00};
	static const uint8_t X_SEL[] = {0x40,0x69,0x00,0x28,0x54,0xd0,0x41,0x68,0x00,0x29,0x51,0xd1,0x14,0xf1,0x08,0x01};
	static const uint8_t X_DB[] = {0x14,0xf1,0x30,0x02,0x00,0x68,0x14,0xf1,0x48,0x03,0xcd,0xe9,0x00,0x65};
	static const uint8_t X_DONE[] = {0x2d,0xe9,0xf0,0x41,0x84,0xb0};
	static const uint8_t nop[2] = {0x00, 0xbf};
	SceIoStat st;
	if (!dragout_on || uid_mkjob < 0 || uid_reload < 0) return;
	if (sceIoGetstat(NEST_DATA_DIR "/nonewfolder", &st) >= 0) {
		nest_log("[nest] nonewfolder file found, no new folders inside folders");
		return;
	}
	uint32_t create = thumb_blx_target(seg0 + DB_CALL), move = find_lsdb_move(seg0);
	if (!code_matches(seg0 + CTOR, X_CTOR, sizeof(X_CTOR)) ||
	    !bytes_equal(seg0 + CTOR_END, X_CTOR_END, sizeof(X_CTOR_END)) ||
	    !bytes_equal(seg0 + SEL, X_SEL, sizeof(X_SEL)) ||
	    !bytes_equal(seg0 + DB_PRE, X_DB, sizeof(X_DB)) ||
	    !code_matches(seg0 + DONE, X_DONE, sizeof(X_DONE)) ||
	    !thumb_bl_targets(seg0 + MAKE_CALL, seg0 + MAKE) ||
	    !thumb_bl_targets(seg0 + JOB_CALL, seg0 + p->mkfolderjob) ||
	    create < shell_seg0_lo || create >= shell_seg0_hi || !move) {
		nest_log("[nest] new folder menu signature mismatch, no new folders inside folders");
		return;
	}
	shell_mkfolder = ((uint32_t)seg0 + MAKE) | 1u;
	lsdb_create = (fn6_t)create;   /* ARM import koprusu */
	lsdb_move = (fn5_t)move;
	/* Sira onemli: menuyu acan kanca en son */
	uid_dbcall = redirect_call(modid, seg0, DB_CALL, (const void *)dbcreate_call);
	if (uid_dbcall >= 0) uid_mkcall = redirect_call(modid, seg0, MAKE_CALL, (const void *)mkfolder_call);
	if (uid_mkcall >= 0) {
		tai_offset_args_t a;
		a.size = sizeof(a); a.modid = modid; a.segidx = 0; a.offset = SEL + 10;
		a.thumb = 0; a.source = nop; a.source_size = sizeof(nop);
		uid_menusel = taiInjectDataForUser(&a);
	}
	if (uid_menusel >= 0) uid_menuctor = hook_at(&ref_menuctor, modid, CTOR, (const void *)menuctor_hook);
	newfolder_on = uid_menuctor >= 0;
	if (!newfolder_on) {
		if (uid_menusel>=0 && taiInjectRelease(uid_menusel)>=0) uid_menusel=-1;
		if (uid_mkcall>=0 && taiInjectRelease(uid_mkcall)>=0) uid_mkcall=-1;
		if (uid_dbcall>=0 && taiInjectRelease(uid_dbcall)>=0) uid_dbcall=-1;
		nest_log("[nest] new folder hooks failed");
	}
}

/* ===================================================================
 *  Ic klasorde ikinci halka
 *
 *  Klasor halkasi kendi sinifiyla cizilir. O sinifin tablosundaki "ciz"
 *  adresi bizimkine cevrilir: once Shell'inki aynen, ic klasordeysek bir kez
 *  daha, biraz kucuk ve buz mavisi. Nesneye yazilmaz; yalnizca matrisin
 *  yigindaki kopyasi degisir.
 * =================================================================== */
#define RING_SCALE   0.95f           /* halkaya ~21 px iceriden */
#define RING_PASSES  2               /* halka resmi yari saydam: iki kat cizim daha belirgin */
#define RING_FADE_US 180000
static const uint8_t RING_RGB[3] = {0x84, 0xD0, 0xFF};
typedef void (*ring_fn_t)(uint32_t self, const float *world, uint32_t color, float alpha);
static ring_fn_t shell_ring_draw;

static __attribute__((target("thumb"), noinline))
void ring_draw_hook(uint32_t self, const float *world, uint32_t color, float alpha)
{
	static SceInt64 last;
	static float level;
	shell_ring_draw(self, world, color, alpha);

	/* gecis: ic klasore girince belirir, cikinca soner */
	SceInt64 now = sceKernelGetSystemTimeWide(), dt = now - last;
	last = now;
	float step = dt < 0 || dt > 250000 ? 1.0f : (float)(int)dt / (float)RING_FADE_US;
	if (nest_depth > 0) { level += step; if (level > 1.0f) level = 1.0f; }
	else                { level -= step; if (level < 0.0f) level = 0.0f; }
	if (level <= 0.0f) return;

	/* m = world * T(merkez) * S(k) * T(-merkez); sutunlar 4'er float */
	float m[16] __attribute__((aligned(16)));
	const float *c = (const float *)(self + 0x68);     /* halkanin merkezi */
	float x = c[0] * (1.0f - RING_SCALE), y = c[1] * (1.0f - RING_SCALE);
	for (int i = 0; i < 4; i++) {
		m[i]      = world[i] * RING_SCALE;
		m[4 + i]  = world[4 + i] * RING_SCALE;
		m[8 + i]  = world[8 + i];
		m[12 + i] = world[12 + i] + world[i] * x + world[4 + i] * y;
	}
	uint32_t tint = color & 0xFF000000u;
	for (int i = 0; i < 3; i++)
		tint |= (((color >> (8 * i)) & 0xFFu) * RING_RGB[i] / 255u) << (8 * i);
	for (int i = 0; i < RING_PASSES; i++)
		shell_ring_draw(self, m, tint, alpha * level);
}

static void install_ring(SceUID modid, const uint8_t *seg0)
{
	enum { CTOR_VT = 0xD832C, DRAW = 0xD8644, LAYOUT = 0xD8A5C, SLOT = 0x14, SLOT_LAYOUT = 0x48 };
	/* tablo = movw/movt + 8; Draw girisi; UpdateLayout girisi */
	static const uint8_t X_VT[] = {0x41,0xf6,0x00,0x21,0xc8,0xf2,0x58,0x11,0x08,0x31,0x21,0x60};
	static const uint8_t X_DRAW[] = {0x2d,0xe9,0xf0,0x47,0x2d,0xed,0x02,0x8a,0xa2,0xb0};
	static const uint8_t X_LAY[] = {0xd0,0xed,0x06,0x0b,0xd0,0xed,0x08,0x1b};
	static uint32_t fn;
	SceIoStat st;
	if (uid_open < 0 || uid_close < 0) return;
	if (sceIoGetstat(NEST_DATA_DIR "/noring", &st) >= 0) {
		nest_log("[nest] noring file found, no second ring in inner folders");
		return;
	}
	if (shell_seg0_hi - shell_seg0_lo < LAYOUT + 0x60 ||
	    !code_matches(seg0 + CTOR_VT, X_VT, sizeof(X_VT)) ||
	    !bytes_equal(seg0 + DRAW, X_DRAW, sizeof(X_DRAW)) ||
	    !bytes_equal(seg0 + LAYOUT, X_LAY, sizeof(X_LAY))) goto bad;
	uint32_t vt = (thumb_imm16(seg0 + CTOR_VT) | (thumb_imm16(seg0 + CTOR_VT + 4) << 16)) + 8;
	if ((vt & 3u) || vt < shell_seg0_lo || vt > shell_seg0_hi - 0x50 ||
	    rd32(vt + SLOT) != (((uint32_t)seg0 + DRAW) | 1u) ||
	    rd32(vt + SLOT_LAYOUT) != (((uint32_t)seg0 + LAYOUT + 1))) goto bad;
	shell_ring_draw = (ring_fn_t)(((uint32_t)seg0 + DRAW) | 1u);
	fn = (uint32_t)ring_draw_hook | 1u;
	tai_offset_args_t a;
	a.size = sizeof(a); a.modid = modid; a.segidx = 0; a.offset = vt + SLOT - (uint32_t)seg0;
	a.thumb = 0; a.source = &fn; a.source_size = sizeof(fn);
	uid_ring = taiInjectDataForUser(&a);
	return;
bad:
	nest_log("[nest] ring signature mismatch, no second ring in inner folders");
}

/* Shell ana ekrani kurdu mu? Global yonetici ve gorunum/kuyruk alanlari
 * dolana kadar bekle. Donus: beklenen sure (ms). */
static int wait_shell_ready(void)
{
	tai_module_info_t ti;
	ti.size = sizeof(ti);
	SceKernelModuleInfo mi;
	int waited = 0;
	/* SceShell modulu ve segment bilgisi */
	for (;;) {
		if (taiGetModuleInfo("SceShell", &ti) >= 0) {
			sceClibMemset(&mi, 0, sizeof(mi));
			mi.size = sizeof(mi);
			if (sceKernelGetModuleInfo(ti.modid, &mi) >= 0) break;
		}
		if (waited >= 60000) return -1;
		sceKernelDelayThread(100 * 1000); waited += 100;
	}
	shell_profile = shell_profile_find(mi.segments[0].vaddr,
		mi.segments[0].memsz, mi.segments[1].memsz);
	if (!shell_profile || !mi.segments[1].vaddr) return -1;
	uint32_t seg1 = (uint32_t)mi.segments[1].vaddr;
	for (;;) {
		uint32_t g = rd32(seg1 + shell_profile->seg1_g);
		if (g && rd32(g + 0x4) && rd32(g + 0x24)) break;
		if (waited >= 60000) {
			nest_log("[nest] no Shell ready signal, no hooks");
			return -1;
		}
		sceKernelDelayThread(100 * 1000); waited += 100;
	}
	sceKernelDelayThread(1000 * 1000);   /* ilk karelerin oturmasi icin */
	return waited + 1000;
}

static int setup(SceSize args, void *argp)
{
	(void)args; (void)argp;

	/* Her acilista yeni log: onceki oturumunki log.prev.txt olarak kalir */
	sceIoMkdir("ux0:data", 0777);
	sceIoMkdir(NEST_DATA_DIR, 0777);
	sceIoRemove(NEST_DATA_DIR "/log.prev.txt");
	sceIoRename(NEST_LOG_PATH, NEST_DATA_DIR "/log.prev.txt");
	nest_log("[nest] nestfolder 1.1.2");

	SceIoStat st;
	if (sceIoGetstat(NEST_DATA_DIR "/delay20", &st) >= 0) {
		sceKernelDelayThread(20 * 1000 * 1000);
		nest_log("[nest] delay20: waited 20 s");
	}
	{
		int ms = wait_shell_ready();
		if (ms < 0) { nest_log("[nest] unsupported or unavailable Shell"); return 0; }
		nest_log("[nest] Shell ready, active after %d ms", ms);
	}

	if (sceIoGetstat(DISABLE_PATH, &st) >= 0) {
		nest_log("[nest] disable file found, plugin off");
		return 0;
	}

	snapshot_mode = sceIoGetstat(NEST_DATA_DIR "/snapshot", &st) >= 0;
	if (snapshot_mode) nest_log("[nest] snapshot mode (old copy behaviour)");
	install_hooks();
	return 0;
}

static SceUID setup_thread = -1;
int module_start(SceSize args, void *argp)
{
	(void)args; (void)argp;
	SceUID th = sceKernelCreateThread("nestfolder_setup", setup,
		0x10000100 + 30, 0x4000, 0, 0, NULL);
	if (th < 0) return SCE_KERNEL_START_FAILED;
	setup_thread = th;
	if (sceKernelStartThread(th, 0, NULL)<0) {
		sceKernelDeleteThread(th);
		setup_thread = -1;
		return SCE_KERNEL_START_FAILED;
	}
	return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize args, void *argp)
{
	(void)args; (void)argp;
	/* Never unload callback code beneath setup or an open fake item. */
	if (setup_thread >= 0) {
		SceUInt timeout=0;
		if (sceKernelWaitThreadEnd(setup_thread,NULL,&timeout)<0) return SCE_KERNEL_STOP_CANCEL;
		sceKernelDeleteThread(setup_thread);
		setup_thread=-1;
	}
	if (cur_slot>=0 || in_internal || in_reload || ho.on || mf.on ||
	    __atomic_load_n(&mk_busy,__ATOMIC_ACQUIRE)) return SCE_KERNEL_STOP_CANCEL;
	dragout_on = 0;
	newfolder_on = 0;
	if (uid_ring >= 0) { if (taiInjectRelease(uid_ring) < 0) return SCE_KERNEL_STOP_CANCEL; uid_ring = -1; }
	if (uid_menuctor >= 0) { if (taiHookRelease(uid_menuctor, ref_menuctor) < 0) return SCE_KERNEL_STOP_CANCEL; uid_menuctor = -1; }
	if (uid_menusel >= 0) { if (taiInjectRelease(uid_menusel) < 0) return SCE_KERNEL_STOP_CANCEL; uid_menusel = -1; }
	if (uid_mkcall >= 0) { if (taiInjectRelease(uid_mkcall) < 0) return SCE_KERNEL_STOP_CANCEL; uid_mkcall = -1; }
	if (uid_dbcall >= 0) { if (taiInjectRelease(uid_dbcall) < 0) return SCE_KERNEL_STOP_CANCEL; uid_dbcall = -1; }
	if (uid_move >= 0) { if (taiHookRelease(uid_move, ref_move) < 0) return SCE_KERNEL_STOP_CANCEL; uid_move = -1; }
	if (uid_moveend >= 0) { if (taiHookRelease(uid_moveend, ref_moveend) < 0) return SCE_KERNEL_STOP_CANCEL; uid_moveend = -1; }
	if (uid_layout >= 0) { if (taiHookRelease(uid_layout, ref_layout) < 0) return SCE_KERNEL_STOP_CANCEL; uid_layout = -1; }
	ho_end();
	nest_clear();
	for (int k = 0; k < NPEND; k++) {
		if (pend_used[k]) { ref_drop(pend_rctrl[k]); pend_used[k] = 0; }
		ref_drop(pend_late[k]); pend_late[k] = 0;
	}
	if (uid_isfolder >= 0) { if (taiHookRelease(uid_isfolder, ref_isfolder) < 0) return SCE_KERNEL_STOP_CANCEL; uid_isfolder = -1; }
	if (uid_capture >= 0) { if (taiHookRelease(uid_capture, ref_capture) < 0) return SCE_KERNEL_STOP_CANCEL; uid_capture = -1; }
	if (uid_fladd >= 0) { if (taiHookRelease(uid_fladd, ref_fladd) < 0) return SCE_KERNEL_STOP_CANCEL; uid_fladd = -1; }
	if (uid_fldel >= 0) { if (taiHookRelease(uid_fldel, ref_fldel) < 0) return SCE_KERNEL_STOP_CANCEL; uid_fldel = -1; }
	if (uid_open >= 0) { if (taiHookRelease(uid_open,  ref_open) < 0) return SCE_KERNEL_STOP_CANCEL; uid_open = -1; }
	if (uid_close >= 0) { if (taiHookRelease(uid_close, ref_close) < 0) return SCE_KERNEL_STOP_CANCEL; uid_close = -1; }
	if (uid_mkjob >= 0) { if (taiHookRelease(uid_mkjob, ref_mkjob) < 0) return SCE_KERNEL_STOP_CANCEL; uid_mkjob = -1; }
	if (uid_capcall >= 0) { if (taiInjectRelease(uid_capcall) < 0) return SCE_KERNEL_STOP_CANCEL; uid_capcall = -1; }
	if (uid_imgget >= 0) { if (taiHookRelease(uid_imgget, ref_imgget) < 0) return SCE_KERNEL_STOP_CANCEL; uid_imgget = -1; }
	if (uid_capfin >= 0) { if (taiHookRelease(uid_capfin, ref_capfin) < 0) return SCE_KERNEL_STOP_CANCEL; uid_capfin = -1; }
	if (uid_reload >= 0) { if (taiHookRelease(uid_reload, ref_reload) < 0) return SCE_KERNEL_STOP_CANCEL; uid_reload = -1; }
	return SCE_KERNEL_STOP_SUCCESS;
}
