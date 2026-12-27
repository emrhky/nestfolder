/* Compile as an isolated ARM executable. No Vita services or live data. */
#include "../../src/main.c"
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
#define P(x) ((uint32_t)(x))

static uint32_t global[128], manager[128], page[128], vt[16];
static uint32_t outer[32], inner[32], rec[32], ctrl[4], rc[4], info[16];
static uint32_t opens, closes;
static uint32_t page_id(uint32_t p) { return p==P(page) ? -11u : 0; }
static uint32_t fake_open(uint32_t h,uint32_t a,uint32_t b,uint32_t c) {
	(void)a;(void)b;(void)c;
	manager[0xfc/4]=P(page);
	page[0x68/4]=rd32(h);
	opens++;
	return 1;
}
static uint32_t fake_close(uint32_t a,uint32_t b,uint32_t c,uint32_t d) {
	(void)a;(void)b;(void)c;(void)d;
	manager[0xfc/4]=0;
	closes++;
	return 1;
}
static struct _tai_hook_user op={0,0,fake_open}, cl={0,0,fake_close};
static const shell_profile_t profile={.seg1_g=0,.seg1_view=4};
/* Disable log output in fault paths. */
int sceClibVsnprintf(char *d, SceSize n, const char *fmt, va_list args)
{ (void)d; (void)n; (void)fmt; (void)args; return -1; }
static int moves, creates, fail, invalid;
static uint32_t move_db(uint32_t client,uint32_t fp,uint32_t fs,uint32_t tp,uint32_t ts)
{
	(void)client;
	if (!rows_have(fp,fs,-11u,2) || !rows_have(tp,ts,0,4)) invalid++;
	moves++;
	return (moves==1 && fail==1) || (moves==2 && fail==3);
}
static uint32_t create_db(uint32_t client,uint32_t pg,uint32_t icon,uint32_t folder,uint32_t img,uint32_t len)
{
	(void)client; (void)icon; (void)img; (void)len;
	if (pg!=0 || rd32(rd32(folder)+8)!=4) invalid++;
	creates++;
	return fail==2;
}
int run_tests(void)
{
	shell_profile=&profile;
	shell_seg0_lo=0x81000000; shell_seg0_hi=0x81100000;
	shell_seg1=P(global); global[0]=P(manager);
	ref_open=P(&op); ref_close=P(&cl);
	page[0]=P(vt); vt[7]=P(page_id);
	ctrl[1]=rc[1]=1;
	uint32_t parent[]={P(outer),P(ctrl)}, child[]={P(inner),P(rc)};
	inner[0x14/4]=P(page); inner[0x34/4]=P(rec); inner[0x38/4]=P(rc);
	rec[0x4c/4]=P(info); rec[0x24/4]=5;
	for (int i=0;i<1000;i++) {
		CHECK(open_hook(P(parent),0,0,0)==1);
		CHECK(open_hook(P(child),0,0,0)==1);
		CHECK(nest_depth==1 && rc[1]==2 && ctrl[1]==2);
		CHECK(cont_get_x(rd32(open_folder_item()+0x14))==-11u);
		CHECK(!open_hook(P(child),0,0,0));
		CHECK(close_hook(1,0,0,0)==1 && open_folder_item()==P(outer));
		CHECK(close_hook(0,0,0,0)==1 && cur_slot==-1);
		CHECK(!nest_depth && rc[1]==1 && ctrl[1]==1);
	}
	CHECK(opens==3000 && closes==3000);
	CHECK(open_hook(P(parent),0,0,0));
	inner[0x38/4]=0;
	CHECK(!open_hook(P(child),0,0,0) && open_folder_item()==P(outer));
	CHECK(close_hook(0,0,0,0));
	inner[0x38/4]=P(rc);
	pend_add(P(inner)); pend_add(P(inner));
	CHECK(rc[1]==2);
	pend_flush(); pend_add(P(inner));
	CHECK(rc[1]==3 && pend_used[1]);
	pend_flush(); pend_flush();
	CHECK(rc[1]==1);
	uint32_t data[32]={3}, buf[33]={0};
	pvec_t v, src={P(data),0xffffffff,32,0};
	CHECK(!vec_plus(&v,buf,P(&src),4,1,5));
	CHECK(rows_have(P(&src),P(&src),0,0));
	src.size=30; buf[32]=123;
	CHECK(vec_plus(&v,buf,P(&src),4,1,5) && v.size==32 && buf[31]==5 && buf[32]==123);
	info[1]=65; CHECK(has_subfolder(P(rec)));
	info[1]=1; info[0]=P(data); data[0]=P("FLDR00042"); data[1]=9;
	CHECK(has_subfolder(P(rec)));
	data[0]=P("PCSG00042"); CHECK(!has_subfolder(P(rec)));
	data[0]=0x9ffffffc; CHECK(has_subfolder(P(rec)));
	lsdb_move=move_db; lsdb_create=create_db;
	uint32_t folder=P(rec);
	for (fail=0;fail<4;fail++) {
		moves=creates=0;
		rec[2]=2;
		mk[0]=(mk_t){.on=1,.folder=-11,.hpage=0,.slot=2,.hslot=4};
		newfolder_on=1;
		uint32_t result=dbcreate_call(0,-11u,0,P(&folder),0,0);
		CHECK(result==(fail!=0) && !invalid && rec[2]==2 && !mk[0].on);
		CHECK(moves==(fail==1?1:2) && creates==(fail!=1));
		CHECK(newfolder_on==(fail!=3));
	}
	char id[10];
	fldr_mark(1); CHECK(fldr_alloc(id)==0 && bytes_equal((uint8_t*)id,(uint8_t*)"FLDR00002",10));
	fldr_next=100000; CHECK(fldr_alloc(id)<0);
	for (unsigned i=0;i<sizeof(shell_profiles)/sizeof(*shell_profiles);i++) {
		const shell_profile_t *p=&shell_profiles[i];
		CHECK(p->seg1_g<=p->seg1_size-4 && p->seg1_view<=p->seg1_size-4);
		#define SITE(x) CHECK(p->x && p->x < p->seg0_size-24)
		SITE(folder_open); SITE(folder_close); SITE(fl_add); SITE(fl_del); SITE(gate1);
		SITE(gate2); SITE(isfolder); SITE(iconcapture); SITE(mkfolderjob); SITE(str_assign);
		SITE(wstr_assign); SITE(reload); SITE(capfin); SITE(reload_from_ctor); SITE(imgget);
		SITE(cap_child_ret); SITE(cap_call); SITE(cap_pos); SITE(cap_list); SITE(fldr_param);
	}
	CHECK(!shell_profile_find((uint8_t*)data,1,2));
	uint8_t bl[4] __attribute__((aligned(4)));
	CHECK(thumb_bl_encode(bl,P(bl),P(bl)-101) && thumb_bl_targets(bl,(uint8_t*)(P(bl)-102)));
	CHECK(!thumb_bl_encode(bl,P(bl),P(bl)+0x2000001));
	return 0;
}
