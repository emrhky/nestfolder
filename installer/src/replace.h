#ifndef NEST_REPLACE_H
#define NEST_REPLACE_H

/* Shared with the mock filesystem tests. Callers provide file and log helpers. */
typedef struct {
	const char *dst;
	char tmp[128], old[128];
	int had, saved, published;
	fsum_t before, after;
} change_t;

static int stage(change_t *c, const char *dst, const char *src, const char *text)
{
	c->dst = dst;
	if (strlen(dst)+10 >= sizeof(c->tmp)) return -1;
	snprintf(c->tmp,sizeof(c->tmp),"%s.nest_tmp",dst);
	snprintf(c->old,sizeof(c->old),"%s.nest_old",dst);
	if (exists(c->old)) {
		LOGE("Previous operation incomplete. Check %s",c->old);
		return -1;
	}
	c->had = exists(dst);
	if (c->had && file_sum(dst,&c->before)<0) return -1;
	if (src) return copy_verified(src,c->tmp,&c->after);
	int n = (int)strlen(text);
	if (write_all(c->tmp,text,n)<0 || !same_content(c->tmp,text,n)) return -1;
	return file_sum(c->tmp,&c->after);
}

static int unchanged(change_t *c)
{
	fsum_t now;
	return c->had ? file_sum(c->dst,&now)==0 && sum_eq(&now,&c->before) : !exists(c->dst);
}

static int publish(change_t *c)
{
	fsum_t got;
	if (!unchanged(c)) return -1;
	if (c->had) {
		if (sceIoRename(c->dst,c->old)<0) return -1;
		c->saved=1;
	}
	if (sceIoRename(c->tmp,c->dst)<0) return -1;
	c->published=1;
	return file_sum(c->dst,&got)==0 && sum_eq(&got,&c->after) ? 0 : -1;
}

static int rollback(change_t *c)
{
	if (c->published && sceIoRename(c->dst,c->tmp)<0) return -1;
	if (c->saved && sceIoRename(c->old,c->dst)<0) return -1;
	return unchanged(c) ? 0 : -1;
}

#endif
