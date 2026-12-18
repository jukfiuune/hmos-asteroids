// SPDX-License-Identifier: GPL-2.0-only
/*
 * dec.ko: a stand-in for HarmonyOS's DEC ("data enhance control") device, /dev/dec, for the asteroids port.
 *
 * Userspace ABI (docs/hmdfs-plan.md, "DEC ABI"): sandbox_manager's MacAdapter and appspawn's sandbox_dec push per-token
 * path policies with ioctl(fd, _IOWR('s', nr, struct dec_policy_info)), the struct being 0x2e0 bytes on arm64
 * (checked against the donor's libsandbox_manager_service.z.so and libappspawn_sandbox.z.so: 0xc2e073nn).
 * OpenHarmony's open kernel module (kernel_linux_common_modules/dec) only logs these calls; this one keeps them.
 *
 * Enforcement is not here: sharefs (our patch 0003) asks dec_check() on its override mounts (the Docs view apps get at
 * /storage/Users/currentUser). Nothing else in the kernel consults this table.
 */
#include <linux/module.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/hashtable.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sched.h>

#define DEC_MAX_PATHS 8
#define DEC_RESERVED 64
#define DEC_PATH_MAX 4095
#define DEC_MAX_RULES 8192		/* all tokens together: a bound, not a donor value */

/* OperateMode (sandbox_manager policy_info.h) */
#define DEC_READ	(1 << 0)
#define DEC_WRITE	(1 << 1)
#define DEC_CREATE	(1 << 2)
#define DEC_DELETE	(1 << 3)
#define DEC_RENAME	(1 << 4)
#define DEC_DENY_READ	(1 << 5)
#define DEC_DENY_WRITE	(1 << 6)

struct dec_path_info {
	char __user *path;
	u32 path_len;
	u32 mode;
	bool result;
};

struct dec_policy_info {
	u64 token_id;
	u64 timestamp;
	struct dec_path_info paths[DEC_MAX_PATHS];
	u32 path_num;
	s32 user_id;
	u64 reserved[DEC_RESERVED];
	bool persist;
};

/* Commands by number: sandbox_manager (1-5, 7, 9, 10) and appspawn (1, 8, 12) on the donor. */
enum {
	DEC_SET = 1, DEC_UNSET = 2, DEC_QUERY = 3, DEC_CHECK = 4, DEC_DESTROY = 5,
	DEC_DEL_BY_USER = 7, DEC_SET_PREFIX = 8, DEC_DENY = 9, DEC_DEL_DENY = 10, DEC_IGNORE_CASE = 12,
};

struct dec_rule {
	struct hlist_node node;		/* in dec_rules by token; deny and prefix rules use token 0 */
	u64 token;
	u64 timestamp;
	s32 user_id;
	u32 mode;
	bool persist;
	bool deny;
	u32 len;
	char path[];
};

/*
 * Rules are keyed by the AccessTokenID, the low 32 bits: appspawn passes the full token (attribute flags such as
 * system-app in the high half, as current->token holds it), sandbox_manager the 32-bit id UPMS names the grantee by.
 */
#define DEC_TOKEN(t) ((u64)(u32)(t))

static DEFINE_HASHTABLE(dec_rules, 8);
static DEFINE_RWLOCK(dec_lock);
static unsigned int dec_nrules;
static unsigned long dec_stats[16];

/* path covers target: equal, or a directory prefix of it */
static bool dec_covers(const char *path, u32 len, const char *target, size_t tlen)
{
	if (tlen < len || memcmp(path, target, len))
		return false;
	return tlen == len || target[len] == '/' || (len > 0 && path[len - 1] == '/');
}

/* The access check sharefs asks on its override mounts: 0 if token may do mask (MAY_READ/MAY_WRITE) on path. */
int dec_check(u64 token, const char *path, int mask)
{
	struct dec_rule *r;
	size_t tlen = strlen(path);
	u32 want = 0, have = 0, denied = 0;

	token = DEC_TOKEN(token);
	if (mask & MAY_READ)
		want |= DEC_READ;
	if (mask & (MAY_WRITE | MAY_APPEND))
		want |= DEC_WRITE;
	if (!want)
		return 0;
	read_lock(&dec_lock);
	hash_for_each_possible(dec_rules, r, node, token) {
		if (r->token != token || !dec_covers(r->path, r->len, path, tlen))
			continue;
		have |= r->mode & (DEC_READ | DEC_WRITE);
	}
	hash_for_each_possible(dec_rules, r, node, 0) {
		if (r->token || !r->deny || !dec_covers(r->path, r->len, path, tlen))
			continue;
		denied |= (r->mode & DEC_DENY_READ ? DEC_READ : 0) | (r->mode & DEC_DENY_WRITE ? DEC_WRITE : 0);
	}
	read_unlock(&dec_lock);
	return ((have & ~denied) & want) == want ? 0 : -EACCES;
}
EXPORT_SYMBOL_GPL(dec_check);

static char *dec_get_path(const struct dec_path_info *p)
{
	char *s;

	if (!p->path || p->path_len == 0 || p->path_len > DEC_PATH_MAX)
		return ERR_PTR(-EINVAL);
	s = kmalloc(p->path_len + 1, GFP_KERNEL);
	if (!s)
		return ERR_PTR(-ENOMEM);
	if (copy_from_user(s, p->path, p->path_len)) {
		kfree(s);
		return ERR_PTR(-EFAULT);
	}
	s[p->path_len] = 0;
	if (strlen(s) != p->path_len || s[0] != '/') {	/* embedded NUL or relative: refused, as MacAdapter does */
		kfree(s);
		return ERR_PTR(-EINVAL);
	}
	return s;
}

static bool dec_add(u64 token, const struct dec_policy_info *info, const char *path, u32 mode, bool deny)
{
	struct dec_rule *r;
	size_t len = strlen(path);

	token = DEC_TOKEN(token);
	write_lock(&dec_lock);
	hash_for_each_possible(dec_rules, r, node, token) {
		if (r->token == token && r->deny == deny && r->len == len && !memcmp(r->path, path, len)) {
			r->mode |= mode;
			r->timestamp = info->timestamp;
			r->persist |= info->persist;
			write_unlock(&dec_lock);
			return true;
		}
	}
	write_unlock(&dec_lock);
	if (READ_ONCE(dec_nrules) >= DEC_MAX_RULES)
		return false;
	r = kzalloc(sizeof(*r) + len + 1, GFP_KERNEL);
	if (!r)
		return false;
	r->token = token;
	r->timestamp = info->timestamp;
	r->user_id = info->user_id;
	r->mode = mode;
	r->persist = info->persist;
	r->deny = deny;
	r->len = len;
	memcpy(r->path, path, len + 1);
	write_lock(&dec_lock);
	hash_add(dec_rules, &r->node, token);
	dec_nrules++;
	write_unlock(&dec_lock);
	return true;
}

/* Removes rules of token (or of every token when all_tokens) matching path (NULL: any) and the filter. */
static unsigned int dec_del(u64 token, bool all_tokens, const char *path, bool deny, s32 user_id, bool by_user,
			    u64 timestamp)
{
	struct dec_rule *r;
	struct hlist_node *tmp;
	unsigned int n = 0;
	int bkt;
	size_t len = path ? strlen(path) : 0;
	HLIST_HEAD(gone);

	token = DEC_TOKEN(token);
	write_lock(&dec_lock);
	hash_for_each_safe(dec_rules, bkt, tmp, r, node) {
		if (!all_tokens && r->token != token)
			continue;
		if (r->deny != deny)
			continue;
		if (path && (r->len != len || memcmp(r->path, path, len)))
			continue;
		if (by_user && r->user_id != user_id)
			continue;
		if (timestamp && r->timestamp != timestamp)
			continue;
		hash_del(&r->node);
		hlist_add_head(&r->node, &gone);
		dec_nrules--;
		n++;
	}
	write_unlock(&dec_lock);
	hlist_for_each_entry_safe(r, tmp, &gone, node)
		kfree(r);
	return n;
}

static bool dec_has(u64 token, const char *path, u32 mode, bool exact)
{
	struct dec_rule *r;
	size_t len = strlen(path);
	u32 have = 0;

	token = DEC_TOKEN(token);
	read_lock(&dec_lock);
	hash_for_each_possible(dec_rules, r, node, token) {
		if (r->token != token || r->deny)
			continue;
		if (exact ? (r->len == len && !memcmp(r->path, path, len)) : dec_covers(r->path, r->len, path, len))
			have |= r->mode;
	}
	read_unlock(&dec_lock);
	return (have & mode) == mode;
}

static long dec_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct dec_policy_info *info;
	unsigned int nr = _IOC_NR(cmd), i;
	long ret = 0;

	if (_IOC_TYPE(cmd) != 's' || nr >= ARRAY_SIZE(dec_stats))
		return -ENOTTY;
	dec_stats[nr]++;
	if (_IOC_SIZE(cmd) != sizeof(struct dec_policy_info))
		return -ENOTTY;	/* e.g. donor sandbox_manager's _IOR('s', 13, 16 bytes): unknown, refused */
	info = kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	if (copy_from_user(info, (void __user *)arg, sizeof(*info))) {
		ret = -EFAULT;
		goto out;
	}
	if (info->path_num > DEC_MAX_PATHS) {
		ret = -EINVAL;
		goto out;
	}
	if (nr == DEC_DESTROY) {
		dec_del(info->token_id, false, NULL, false, 0, false, info->timestamp);
		goto out;
	}
	for (i = 0; i < info->path_num; i++) {
		struct dec_path_info *p = &info->paths[i];
		char *path = dec_get_path(p);

		p->result = false;
		if (IS_ERR(path))
			continue;
		switch (nr) {
		case DEC_SET:
			p->result = dec_add(info->token_id, info, path, p->mode & 0x1f, false);
			break;
		case DEC_UNSET:
			dec_del(info->token_id, false, path, false, 0, false, 0);
			p->result = true;
			break;
		case DEC_QUERY:
			p->result = dec_has(info->token_id, path, p->mode & 0x3, false);
			break;
		case DEC_CHECK:
			p->result = dec_has(info->token_id, path, p->mode & 0x3, true);
			break;
		case DEC_DEL_BY_USER:
			dec_del(0, true, path, false, info->user_id, true, 0);
			p->result = true;
			break;
		case DEC_DENY:
			p->result = dec_add(0, info, path, p->mode, true);
			break;
		case DEC_DEL_DENY:
			dec_del(0, false, path, true, 0, false, 0);
			p->result = true;
			break;
		case DEC_SET_PREFIX:	/* appspawn's forced prefix (appdata): accepted, not enforced */
		case DEC_IGNORE_CASE:	/* appspawn's ignore-case dirs: accepted, not enforced */
			p->result = true;
			break;
		default:
			ret = -ENOTTY;
		}
		kfree(path);
		if (ret)
			goto out;
	}
	if (copy_to_user((void __user *)arg, info, sizeof(*info)))
		ret = -EFAULT;
out:
	kfree(info);
	return ret;
}

static const struct file_operations dec_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = dec_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice dec_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "dec",
	.fops = &dec_fops,
	.mode = 0600,
};

/* /sys/module/dec/parameters/stats: calls per command number, and the rule count */
static int dec_stats_get(char *buf, const struct kernel_param *kp)
{
	int i, n = 0;

	for (i = 1; i < ARRAY_SIZE(dec_stats); i++)
		if (dec_stats[i])
			n += scnprintf(buf + n, PAGE_SIZE - n, "%d:%lu ", i, dec_stats[i]);
	n += scnprintf(buf + n, PAGE_SIZE - n, "rules:%u\n", READ_ONCE(dec_nrules));
	return n;
}
static const struct kernel_param_ops dec_stats_ops = { .get = dec_stats_get };
module_param_cb(stats, &dec_stats_ops, NULL, 0444);

/* /sys/module/dec/parameters/rules (root only): "token mode[D] path" per rule, newest bucket order, cut at a page */
static int dec_rules_get(char *buf, const struct kernel_param *kp)
{
	struct dec_rule *r;
	int bkt, n = 0;

	read_lock(&dec_lock);
	hash_for_each(dec_rules, bkt, r, node) {
		if (n > PAGE_SIZE - 300)
			break;
		n += scnprintf(buf + n, PAGE_SIZE - n, "%llu %x%s %.200s\n", r->token, r->mode, r->deny ? "D" : "",
			       r->path);
	}
	read_unlock(&dec_lock);
	return n;
}
static const struct kernel_param_ops dec_rules_ops = { .get = dec_rules_get };
module_param_cb(rules, &dec_rules_ops, NULL, 0400);

static int __init dec_init(void)
{
	BUILD_BUG_ON(sizeof(struct dec_policy_info) != 0x2e0);	/* the donor's request size, 0xc2e073nn */
	return misc_register(&dec_misc);
}

static void __exit dec_exit(void)
{
	misc_deregister(&dec_misc);
	dec_del(0, true, NULL, false, 0, false, 0);
	dec_del(0, true, NULL, true, 0, false, 0);
}

module_init(dec_init);
module_exit(dec_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Stand-in for HarmonyOS's /dev/dec path policy table (asteroids port)");
