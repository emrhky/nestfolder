/* Fault injection for the exact stage/publish/rollback helpers. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define LOGE(...) ((void)0)
typedef int fsum_t;
static int values[6], attempts, fail_at, fail_write, fail_verify;
static int key(const char *p)
{
	return (*p=='b'?3:0) + (strstr(p,".nest_tmp")?1:strstr(p,".nest_old")?2:0);
}
static int exists(const char *p) { return values[key(p)]!=0; }
static int file_sum(const char *p,int *v)
{
	if (fail_verify && attempts==fail_verify && values[key(p)]==2) return -1;
	*v=values[key(p)];
	return *v ? 0 : -1;
}
static int sum_eq(int *a,int *b) { return *a==*b; }
static int copy_verified(const char *src,const char *dst,int *v)
{
	(void)src;
	if (fail_write) return -1;
	*v=values[key(dst)]=2;
	return 0;
}
static int write_all(const char *dst,const char *text,int n)
{
	(void)n;
	int v;
	return copy_verified(text,dst,&v);
}
static int same_content(const char *p,const char *text,int n)
{
	(void)text; (void)n;
	return values[key(p)]==2;
}
static int sceIoRename(const char *from,const char *to)
{
	if (++attempts==fail_at || exists(to) || !exists(from)) return -1;
	values[key(to)]=values[key(from)];
	values[key(from)]=0;
	return 0;
}
#include "../src/replace.h"

static void reset(void)
{
	memset(values,0,sizeof(values));
	values[0]=values[3]=1;
	attempts=fail_at=fail_write=fail_verify=0;
}
int main(void)
{
	for (int i=1;i<=6;i++) {
		reset();
		change_t c[2]={0};
		assert(!stage(c,"a","binary",NULL));
		assert(!stage(c+1,"b",NULL,"text"));
		if (i<=4) fail_at=i;
		else fail_verify=(i-4)*2;
		assert(publish(c)<0 || publish(c+1)<0);
		for (int k=1;k>=0;k--)
			if (c[k].saved || c[k].published) assert(!rollback(c+k));
		assert(values[0]==1 && values[3]==1);
	}
	reset();
	change_t c={0};
	fail_write=1;
	assert(stage(&c,"a","source",NULL)<0 && values[0]==1);
	fail_write=0;
	assert(!stage(&c,"a","source",NULL));
	values[0]=3;
	assert(publish(&c)<0 && values[0]==3);
	values[2]=4;
	assert(stage(&c,"a","source",NULL)<0 && values[2]==4);
	reset();
	values[0]=0;
	assert(!stage(&c,"a","source",NULL));
	assert(!publish(&c) && values[0]==2);
	assert(!rollback(&c) && !exists("a"));
	puts("PASS four rename failures, two verification failures, staging error, concurrent edit, retained backup and new file rollback");
}
