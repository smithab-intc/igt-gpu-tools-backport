// SPDX-License-Identifier: MIT
/*
 * Copyright © 2023 Intel Corporation
 */

/**
 * TEST: Test EU Debugger functionality
 * Category: Core
 * Mega feature: EUdebug
 * Sub-category: EUdebug framework
 * Functionality: eu debugger framework
 * Test category: functionality test
 */

#include <grp.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>

#include "igt.h"
#include "igt_sysfs.h"
#include "igt_x86.h"
#include "intel_pat.h"
#include "lib/igt_syncobj.h"
#include "xe/xe_eudebug.h"
#include "xe/xe_ioctl.h"
#include "xe/xe_query.h"

/**
 * SUBTEST: sysfs-toggle
 * Functionality: enable
 * Description:
 *	Exercise the debugger enable/disable sysfs toggle logic
 */
static void test_sysfs_toggle(int fd)
{
	xe_eudebug_enable(fd, false);
	igt_assert(!xe_eudebug_debugger_available(fd));

	xe_eudebug_enable(fd, true);
	igt_assert(xe_eudebug_debugger_available(fd));
	xe_eudebug_enable(fd, true);
	igt_assert(xe_eudebug_debugger_available(fd));

	xe_eudebug_enable(fd, false);
	igt_assert(!xe_eudebug_debugger_available(fd));
	xe_eudebug_enable(fd, false);
	igt_assert(!xe_eudebug_debugger_available(fd));

	xe_eudebug_enable(fd, true);
	igt_assert(xe_eudebug_debugger_available(fd));
}

#define STAGE_PRE_DEBUG_RESOURCES_DONE	1
#define STAGE_DISCOVERY_DONE		2

#define CREATE_VM			BIT(0)
#define CREATE_VMS			BIT(1)
#define CREATE_EXEC_QUEUES		BIT(2)
#define VM_BIND				BIT(3)
#define VM_BIND_VM_DESTROY		BIT(4)
#define VM_BIND_OP_MAP_USERPTR		BIT(5)
#define VM_BIND_DELAY_UFENCE_ACK	BIT(6)
#define VM_BIND_UFENCE_DISCONNECT	BIT(7)
#define VM_BIND_UFENCE_SIGINT_CLIENT	BIT(8)
#define VM_BIND_UFENCE_DEBUG_DATA	BIT(9)
#define VM_BIND_UFENCE_NO_ACK		BIT(10)
#define TEST_FAULTABLE			BIT(30)
#define TEST_DISCOVERY			BIT(31)

#define PAGE_SIZE SZ_4K

#define BO_ADDR 0x1a0000

struct ufence_priv;
struct vm_bind_clear_priv;

struct xe_eudebug_private_data {
	uint64_t flags;
	struct drm_xe_engine_class_instance *hwe;
	struct vm_bind_clear_priv *vm_bind_priv;
	struct ufence_priv *uf_priv;
};

static struct xe_eudebug_private_data *
xe_eudebug_private_data_create(uint64_t flags)
{
	struct xe_eudebug_private_data *data;

	data = mmap(0, ALIGN(sizeof(*data), PAGE_SIZE),
		    PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	igt_assert(data != MAP_FAILED);

	data->flags = flags;

	return data;
}

static void xe_eudebug_private_data_destroy(struct xe_eudebug_private_data *data)
{
	munmap(data, ALIGN(sizeof(*data), PAGE_SIZE));
}

static void basic_vm_bind_client(struct xe_eudebug_client *c)
{
	uint32_t vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
	struct xe_eudebug_private_data *data = c->data;
	bool test_discovery = data->flags & TEST_DISCOVERY;
	uint64_t addr = 0x1a0000;
	size_t range = 0x1000;

	xe_eudebug_client_vm_bind_debug_data_add(c, vm, 0, addr, range,
						 PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
						 NULL, NULL, 0);

	if (test_discovery) {
		xe_eudebug_client_signal_stage(c, STAGE_PRE_DEBUG_RESOURCES_DONE);
		xe_eudebug_client_wait_stage(c, STAGE_DISCOVERY_DONE);
	}

	xe_eudebug_client_vm_bind_debug_data_remove(c, vm, addr, range);

	xe_eudebug_client_vm_destroy(c, vm);
}

static void vm_bind_add_debug_data(struct xe_eudebug_client *c, uint32_t vm,
				   uint64_t addr, uint64_t range)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = { 0, };

	op_ext.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
	op_ext.base.next_extension = 0;
	op_ext.base.pad = 0;

	op_ext.pseudopath = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA;
	op_ext.flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;

	op_ext.addr = addr;
	op_ext.range = range;
	op_ext.offset = 0;
	op_ext.reserved = 0;

	___xe_vm_bind(c->fd, vm, 0, 0, 0, 0, 0,
		      PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA, 0, NULL, 0, 0,
		      0, 0, to_user_pointer(&op_ext));
}

static void basic_vm_bind_vm_destroy_client(struct xe_eudebug_client *c)
{
	uint32_t vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
	struct xe_eudebug_private_data *data = c->data;
	bool test_discovery = data->flags & TEST_DISCOVERY;
	uint64_t addr = 0x1a0000;
	uint64_t range = 0x1000;

	if (test_discovery) {
		vm = xe_vm_create(c->fd, XE_EUDEBUG_VM_FLAGS, 0);

		vm_bind_add_debug_data(c, vm, addr, range);

		xe_vm_destroy(c->fd, vm);

		xe_eudebug_client_signal_stage(c, STAGE_PRE_DEBUG_RESOURCES_DONE);
		xe_eudebug_client_wait_stage(c, STAGE_DISCOVERY_DONE);
	} else {
		vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
		xe_eudebug_client_vm_bind_debug_data_add(c, vm, 0, addr, range,
							 PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
							 NULL, NULL, 0);
		xe_eudebug_client_vm_destroy(c, vm);
	}
}

#define BO_ITEMS 4096
#define MIN_BO_SIZE (BO_ITEMS * sizeof(uint64_t))

union buf_id {
	uint32_t fd;
	void *userptr;
};

struct bind_list {
	uint32_t vm;
	union buf_id *bo;
	struct drm_xe_vm_bind_op *bind_ops;
	unsigned int n;
	bool byte_pattern;
};

static void *bo_get_ptr(int fd, struct drm_xe_vm_bind_op *o)
{
	void *ptr;

	if (o->op != DRM_XE_VM_BIND_OP_MAP_USERPTR)
		ptr = xe_bo_map(fd, o->obj, o->range);
	else
		ptr = (void *)(uintptr_t)o->userptr;

	igt_assert(ptr);

	return ptr;
}

static void bo_put_ptr(int fd, struct drm_xe_vm_bind_op *o, void *ptr)
{
	if (o->op != DRM_XE_VM_BIND_OP_MAP_USERPTR)
		munmap(ptr, o->range);
}

static void bo_prime(int fd, struct drm_xe_vm_bind_op *o)
{
	uint64_t *d;
	uint64_t i;

	d = bo_get_ptr(fd, o);

	for (i = 0; i < o->range / sizeof(*d); i++)
		d[i] = o->addr + i;

	bo_put_ptr(fd, o, d);
}

static void bo_check(int fd, struct drm_xe_vm_bind_op *o)
{
	uint64_t *d;
	uint64_t i;

	d = bo_get_ptr(fd, o);

	for (i = 0; i < o->range / sizeof(*d); i++)
		igt_assert_eq(d[i], o->addr + i + 1);

	bo_put_ptr(fd, o, d);
}

/*
 * Byte pattern for the vm access alignment test. Derived from the address so
 * that a byte copied to or from the wrong offset does not match, and inverted
 * between the generations so that every byte changes when rewritten.
 */
static uint8_t vm_access_pattern(uint64_t va, unsigned int gen)
{
	uint64_t x = (va + 1) * 0x9e3779b97f4a7c15ull;

	x ^= x >> 29;
	x *= 0xbf58476d1ce4e5b9ull;
	x ^= x >> 32;

	return (uint8_t)(gen ? ~x : x);
}

/*
 * Accessing vram through the cpu mapping a byte at a time takes around a
 * microsecond per byte, so the byte pattern goes through it in bulk.
 */
#define BO_BYTES_CHUNK SZ_1M

static void bo_prime_bytes(int fd, struct drm_xe_vm_bind_op *o)
{
	struct timespec t = {};
	uint8_t *d, *buf;
	uint64_t i, j, len;

	igt_nsec_elapsed(&t);

	buf = malloc(BO_BYTES_CHUNK);
	igt_assert(buf);
	d = bo_get_ptr(fd, o);

	for (i = 0; i < o->range; i += len) {
		len = min_t(uint64_t, o->range - i, BO_BYTES_CHUNK);

		for (j = 0; j < len; j++)
			buf[j] = vm_access_pattern(o->addr + i + j, 0);

		memcpy(d + i, buf, len);
	}

	bo_put_ptr(fd, o, d);
	free(buf);

	igt_debug("client: primed 0x%llx bytes at 0x%llx in %.3f s\n",
		  o->range, o->addr, igt_nsec_elapsed(&t) / 1e9);
}

static void bo_check_bytes(int fd, struct drm_xe_vm_bind_op *o)
{
	struct timespec t = {};
	uint8_t *d, *buf;
	uint64_t i, j, len;

	igt_nsec_elapsed(&t);

	buf = malloc(BO_BYTES_CHUNK);
	igt_assert(buf);
	d = bo_get_ptr(fd, o);

	for (i = 0; i < o->range; i += len) {
		len = min_t(uint64_t, o->range - i, BO_BYTES_CHUNK);

		igt_memcpy_from_wc(buf, d + i, len);

		for (j = 0; j < len; j++)
			igt_assert_f(buf[j] == vm_access_pattern(o->addr + i + j, 1),
				     "va 0x%" PRIx64 ": 0x%02x, expected 0x%02x\n",
				     (uint64_t)o->addr + i + j, buf[j],
				     vm_access_pattern(o->addr + i + j, 1));
	}

	bo_put_ptr(fd, o, d);
	free(buf);

	igt_debug("client: checked 0x%llx bytes at 0x%llx in %.3f s\n",
		  o->range, o->addr, igt_nsec_elapsed(&t) / 1e9);
}

static union buf_id *vm_create_objects(int fd, uint32_t bo_placement, uint32_t vm,
				       unsigned int size, unsigned int n)
{
	union buf_id *bo;
	unsigned int i;

	bo = calloc(n, sizeof(*bo));
	igt_assert(bo);

	for (i = 0; i < n; i++) {
		if (bo_placement) {
			bo[i].fd = xe_bo_create(fd, vm, size, bo_placement,
						DRM_XE_GEM_CREATE_FLAG_NEEDS_VISIBLE_VRAM);
			igt_assert(bo[i].fd);
		} else {
			bo[i].userptr = aligned_alloc(PAGE_SIZE, size);
			igt_assert(bo[i].userptr);
		}
	}

	return bo;
}

static struct bind_list *create_bind_list(int fd, uint32_t bo_placement,
					  uint32_t vm, unsigned int n,
					  unsigned int target_size)
{
	unsigned int i = target_size ?: MIN_BO_SIZE;
	const unsigned int bo_size = max_t(bo_size, xe_get_default_alignment(fd), i);
	bool is_userptr = !bo_placement;
	struct bind_list *bl;

	bl = malloc(sizeof(*bl));
	bl->vm = vm;
	bl->bo = vm_create_objects(fd, bo_placement, vm, bo_size, n);
	bl->n = n;
	bl->byte_pattern = false;
	bl->bind_ops = calloc(n * 2, sizeof(*bl->bind_ops));
	igt_assert(bl->bind_ops);

	for (i = 0; i < n; i++) {
		struct drm_xe_vm_bind_op *om = &bl->bind_ops[i * 2], *od = &bl->bind_ops[i * 2 + 1];
		struct prelim_drm_xe_vm_bind_op_ext_debug_data *op_ext;

		if (is_userptr) {
			om->userptr = (uintptr_t)bl->bo[i].userptr;
			om->op = DRM_XE_VM_BIND_OP_MAP_USERPTR;
		} else {
			om->obj = bl->bo[i].fd;
			om->op = DRM_XE_VM_BIND_OP_MAP;
		}

		om->range = bo_size;
		om->addr = BO_ADDR + 2 * i * bo_size;
		om->pat_index = intel_get_pat_idx_wb(fd);

		/* debug data */
		op_ext = calloc(1, sizeof(*op_ext));
		op_ext->base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
		op_ext->flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;
		op_ext->pseudopath = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA;
		op_ext->addr = om->addr;
		op_ext->range = om->range;

		od->extensions = to_user_pointer(op_ext);
		od->op = PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA;
		/* annotates a range, maps nothing: pat_index ignored */
		od->pat_index = 0;
	}

	for (i = 0; i < bl->n; i++) {
		struct drm_xe_vm_bind_op *o = &bl->bind_ops[i * 2];

		igt_debug("bo %d: addr 0x%llx, range 0x%llx\n", i, o->addr, o->range);
		bo_prime(fd, o);
	}

	return bl;
}

static void bind_list_prime_bytes(int fd, struct bind_list *bl)
{
	unsigned int i;

	for (i = 0; i < bl->n; i++)
		bo_prime_bytes(fd, &bl->bind_ops[i * 2]);

	bl->byte_pattern = true;
}

/* Move the objects of a not yet bound list back to back from @addr. */
static void bind_list_place(struct bind_list *bl, uint64_t addr)
{
	unsigned int i;

	for (i = 0; i < bl->n; i++) {
		struct drm_xe_vm_bind_op *om = &bl->bind_ops[i * 2], *od = &bl->bind_ops[i * 2 + 1];
		struct prelim_drm_xe_vm_bind_op_ext_debug_data *op_ext = from_user_pointer(od->extensions);

		om->addr = addr;
		op_ext->addr = addr;
		addr += om->range;
	}
}

static void do_bind_list(struct xe_eudebug_client *c,
			 struct bind_list *bl, bool sync)
{
	struct drm_xe_sync uf_sync = {
		.type = DRM_XE_SYNC_TYPE_USER_FENCE,
		.flags = DRM_XE_SYNC_FLAG_SIGNAL,
		.timeline_value = 1337,
	};
	uint64_t *fence_data;

	if (sync) {
		fence_data = aligned_alloc(xe_get_default_alignment(c->fd),
					   sizeof(*fence_data));
		igt_assert(fence_data);
		uf_sync.addr = to_user_pointer(fence_data);
		memset(fence_data, 0, sizeof(*fence_data));
	}

	xe_eudebug_client_vm_bind_array(c, bl->vm, 0, bl->bind_ops, bl->n * 2, &uf_sync,
					sync ? 1 : 0);

	if (sync) {
		xe_wait_ufence(c->fd, fence_data, uf_sync.timeline_value, 0,
			       XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC);
		free(fence_data);
	}
}

static void free_bind_list(struct xe_eudebug_client *c, struct bind_list *bl)
{
	unsigned int i;

	for (i = 0; i < bl->n; i++) {
		struct drm_xe_vm_bind_op *om = &bl->bind_ops[i * 2], *od = &bl->bind_ops[i * 2 + 1];
		struct prelim_drm_xe_vm_bind_op_ext_debug_data *op_ext;
		igt_debug("%d: checking 0x%llx (%lld)\n", i, om->addr, om->addr);

		if (bl->byte_pattern)
			bo_check_bytes(c->fd, om);
		else
			bo_check(c->fd, om);

		om->op = DRM_XE_VM_BIND_OP_UNMAP;
		om->obj = 0;
		od->op = PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA;

		op_ext = from_user_pointer(od->extensions);
		op_ext->offset = 0;
		op_ext->flags = 0;
		memset(op_ext->pathname, 0, sizeof(op_ext->pathname));
	}

	xe_eudebug_client_vm_bind_array(c, bl->vm, 0, bl->bind_ops, bl->n * 2, NULL, 0);

	for (i = 0; i < bl->n; i++) {
		struct drm_xe_vm_bind_op *om = &bl->bind_ops[i * 2], *od = &bl->bind_ops[i * 2 + 1];
		struct prelim_drm_xe_vm_bind_op_ext_debug_data *op_ext;

		if (om->op == DRM_XE_VM_BIND_OP_MAP_USERPTR)
			free(bl->bo[i].userptr);

		op_ext = from_user_pointer(od->extensions);
		free(op_ext);
	}

	free(bl->bind_ops);
	free(bl->bo);
	free(bl);
}

static void run_basic_client(struct xe_eudebug_client *c)
{
	struct xe_eudebug_private_data *data = c->data;
	int i;

	if (data->flags & CREATE_VM) {
		int vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
		xe_eudebug_client_vm_destroy(c, vm);
	}

	if (data->flags & CREATE_VMS) {
		/* Scratch pages and fault mode do not mix on every platform */
		const uint64_t flags[] = {
			XE_EUDEBUG_VM_FLAGS,
			XE_EUDEBUG_VM_FLAGS,
		};
		uint32_t vms[ARRAY_SIZE(flags)];

		for (i = 0; i < ARRAY_SIZE(flags); i++)
			vms[i] = xe_eudebug_client_vm_create(c, flags[i], 0);

		for (i--; i >= 0; i--)
			xe_eudebug_client_vm_destroy(c, vms[i]);
	}

	if (data->flags & CREATE_EXEC_QUEUES) {
		struct drm_xe_exec_queue_create *create;
		struct drm_xe_engine_class_instance *hwe;
		struct drm_xe_ext_set_property eq_ext = {
			.base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY,
			.property = PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG,
			.value = PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE,
		};
		uint32_t vm;

		create = calloc(xe_number_engines(c->fd), sizeof(*create));

		vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);

		i = 0;
		xe_eudebug_for_each_engine(c->fd, hwe) {
			create[i].instances = to_user_pointer(hwe);
			create[i].vm_id = vm;
			create[i].width = 1;
			create[i].num_placements = 1;
			create[i].extensions = to_user_pointer(&eq_ext);
			xe_eudebug_client_exec_queue_create(c, &create[i++]);
		}

		while (--i >= 0)
			xe_eudebug_client_exec_queue_destroy(c, &create[i]);

		xe_eudebug_client_vm_destroy(c, vm);
	}

	if (data->flags & VM_BIND)
		basic_vm_bind_client(c);

	if (data->flags & VM_BIND_VM_DESTROY)
		basic_vm_bind_vm_destroy_client(c);
}

static int read_event(int debugfd, struct prelim_drm_xe_eudebug_event *event)
{
	int ret;

	ret = igt_ioctl(debugfd, PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT, event);
	if (ret < 0)
		return -errno;

	return ret;
}

static int __read_event(int debugfd, struct prelim_drm_xe_eudebug_event *event)
{
	int ret;

	ret = ioctl(debugfd, PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT, event);
	if (ret < 0)
		return -errno;

	return ret;
}

static int poll_event(int fd, int timeout_ms)
{
	int ret;

	struct pollfd p = {
		.fd = fd,
		.events = POLLIN,
		.revents = 0,
	};

	ret = poll(&p, 1, timeout_ms);
	if (ret == -1)
		return -errno;

	return ret == 1 && (p.revents & POLLIN);
}

static int __debug_connect(int fd, int *debugfd, struct prelim_v2_drm_xe_eudebug_connect *param)
{
	int ret = 0;

	*debugfd = igt_ioctl(fd, PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT, param);

	if (*debugfd < 0) {
		ret = -errno;
		igt_assume(ret != 0);
	}

	errno = 0;
	return ret;
}


#define TEST_CONNECT_RENDER BIT(0)

/**
 * SUBTEST: basic-connect
 * Functionality: attach
 * Description:
 *	Exercise XE_EUDEBUG_CONNECT ioctl with passing
 *	valid and invalid params.
 *
 * SUBTEST: basic-connect-render
 * Functionality: attach
 * Description:
 *	Exercise XE_EUDEBUG_CONNECT ioctl against a render node
 *	filedescriptor of the target client.
 */
static void test_connect(int fd, unsigned int flags)
{
	struct prelim_v2_drm_xe_eudebug_connect param = {};
	int debugfd, ret, render_fd, target_fd;
	pid_t *pid;

	pid = mmap(NULL, sizeof(pid_t), PROT_WRITE,
		   MAP_SHARED | MAP_ANON, -1, 0);

	if (flags & TEST_CONNECT_RENDER)
		render_fd = drm_open_driver_render(DRIVER_XE);

	/* get fresh unrelated pid */
	igt_fork(child, 1) {
		if (flags & TEST_CONNECT_RENDER)
			close(fd);
		*pid = getpid();
		igt_info("client in pid %d\n", *pid);
		sleep(5);
	}

	/* XXX build a sync mechanism */
	sleep(1);
	target_fd = xe_eudebug_fd_for_pid(*pid);
	igt_assert(target_fd >= 0);
	munmap(pid, sizeof(pid_t));

	param.fd = target_fd + random() + 1;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert(debugfd == -1);
	igt_assert_eq(ret, -EBADF);

	param.fd = 0;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert(debugfd == -1);
	igt_assert_eq(ret, -EINVAL);

	param.fd = target_fd;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert_neq(debugfd, -1);
	igt_assert_eq(ret, 0);

	close(debugfd);

	param.fd = xe_eudebug_fd_for_pid(getpid());
	igt_assert((int)param.fd >= 0);
	param.reserved = ~0;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert(debugfd == -1);
	igt_assert_eq(ret, -EINVAL);

	param.reserved = 0;
	param.flags = ~0;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert(debugfd == -1);
	igt_assert_eq(ret, -EINVAL);

	param.flags = 0;
	param.extensions = ~0;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert(debugfd == -1);
	igt_assert_eq(ret, -EINVAL);

	param.extensions = 0;
	ret = __debug_connect(fd, &debugfd, &param);
	igt_assert_neq(debugfd, -1);
	igt_assert_eq(ret, 0);

	close(debugfd);
	if (flags & TEST_CONNECT_RENDER)
		close(render_fd);

	igt_waitchildren();
}

static void switch_user(__uid_t uid, __gid_t gid)
{
	struct group *gr;
	__gid_t gr_v;

	/* Users other then root need to belong to video group */
	gr = getgrnam("video");
	igt_assert(gr);

	/* Drop all */
	igt_assert_eq(setgroups(1, &gr->gr_gid), 0);
	igt_assert_eq(setgid(gid), 0);
	igt_assert_eq(setuid(uid), 0);

	igt_assert_eq(getgroups(1, &gr_v), 1);
	igt_assert_eq(gr_v, gr->gr_gid);
	igt_assert_eq(getgid(), gid);
	igt_assert_eq(getuid(), uid);

	igt_assert_eq(prctl(PR_SET_DUMPABLE, 1L), 0);
}

/**
 * SUBTEST: connect-user
 * Functionality: attach
 * Description:
 *	Verify unprivileged XE_EUDEBUG_CONNECT ioctl.
 *	Check:
 *	 - user debugger to user workload connection
 *	 - user debugger to other user workload connection
 *	 - user debugger to privileged workload connection
 */
static void require_unrestricted_ptrace(void)
{
	int scope, fd;
	char buf[16];
	int len;

	fd = open("/proc/sys/kernel/yama/ptrace_scope", O_RDONLY);
	if (fd < 0)
		return;

	len = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (len <= 0)
		return;

	buf[len] = '\0';
	scope = atoi(buf);

	igt_require_f(scope <= 0,
		      "kernel.yama.ptrace_scope is %d, which stops the "
		      "debugger from calling pidfd_getfd() on a sibling "
		      "process. Run 'sysctl -w kernel.yama.ptrace_scope=0' "
		      "to enable this subtest\n", scope);
}

static void test_connect_user(int fd)
{
	struct prelim_v2_drm_xe_eudebug_connect param = {};
	struct passwd *pwd, *pwd2;
	const char *user1 = "lp";
	const char *user2 = "mail";
	int debugfd, ret, i;
	int p1[2], p2[2];
	__uid_t u1, u2;
	__gid_t g1, g2;
	int newfd;
	pid_t pid;

#define NUM_USER_TESTS 4
#define P_APP 0
#define P_GDB 1
	struct conn_user {
		/* u[0] - process uid, u[1] - gdb uid */
		__uid_t u[P_GDB + 1];
		/* g[0] - process gid, g[1] - gdb gid */
		__gid_t g[P_GDB + 1];
		/* Expected fd from open */
		int ret;
		/* Skip this test case */
		int skip;
		const char *desc;
	} test[NUM_USER_TESTS] = {};

	igt_assert(!pipe(p1));
	igt_assert(!pipe(p2));

	/*
	 * The debugger reaches the application's drm fd through
	 * pidfd_getfd(), which needs PTRACE_MODE_ATTACH_REALCREDS. The two
	 * processes below are siblings, so a Yama policy of 1 or above
	 * denies that even when both run as the same user. The failed
	 * pidfd_getfd() then feeds a negative fd into the connect ioctl and
	 * the subtest fails with -EBADF, which looks like a driver bug
	 * rather than a machine policy.
	 */
	require_unrestricted_ptrace();

	pwd = getpwnam(user1);
	igt_require(pwd);
	u1 = pwd->pw_uid;
	g1 = pwd->pw_gid;

	/*
	 * Keep a copy of needed contents as it is a static
	 * memory area and subsequent calls will overwrite
	 * what's in.
	 * However getpwnam() returns NULL if cannot find
	 * user in passwd.
	 */
	setpwent();
	pwd2 = getpwnam(user2);
	if (pwd2) {
		u2 = pwd2->pw_uid;
		g2 = pwd2->pw_gid;
	}

	test[0].skip = !pwd;
	test[0].u[P_GDB] = u1;
	test[0].g[P_GDB] = g1;
	test[0].ret = -EBADF;
	test[0].desc = "User GDB to Root App";

	test[1].skip = !pwd;
	test[1].u[P_APP] = u1;
	test[1].g[P_APP] = g1;
	test[1].u[P_GDB] = u1;
	test[1].g[P_GDB] = g1;
	test[1].ret = 0;
	test[1].desc = "User GDB to User App";

	test[2].skip = !pwd;
	test[2].u[P_APP] = u1;
	test[2].g[P_APP] = g1;
	test[2].ret = 0;
	test[2].desc = "Root GDB to User App";

	test[3].skip = !pwd2;
	test[3].u[P_APP] = u1;
	test[3].g[P_APP] = g1;
	test[3].u[P_GDB] = u2;
	test[3].g[P_GDB] = g2;
	test[3].ret = -EBADF;
	test[3].desc = "User GDB to Other User App";

	if (!pwd2)
		igt_warn("User %s not available in the system. Skipping subtests: %s.\n",
			 user2, test[3].desc);

	for (i = 0; i < NUM_USER_TESTS; i++) {
		if (test[i].skip) {
			igt_debug("Subtest %s skipped\n", test[i].desc);
			continue;
		}
		igt_debug("Executing connection: %s\n", test[i].desc);
		igt_fork(child, 2) {
			if (!child) {
				if (test[i].u[P_APP])
					switch_user(test[i].u[P_APP], test[i].g[P_APP]);

				pid = getpid();
				/* Signal the PID */
				igt_assert(write(p1[1], &pid, sizeof(pid)) == sizeof(pid));
				/* wait with exit */
				igt_assert(read(p2[0], &pid, sizeof(pid)) == sizeof(pid));
			} else {
				newfd = drm_open_driver(DRIVER_XE);

				if (test[i].u[P_GDB])
					switch_user(test[i].u[P_GDB], test[i].g[P_GDB]);

				igt_assert(read(p1[0], &pid, sizeof(pid)) == sizeof(pid));
				param.fd = xe_eudebug_fd_for_pid(pid);

				ret = __debug_connect(newfd, &debugfd, &param);

				/* Release the app first */
				igt_assert(write(p2[1], &pid, sizeof(pid)) == sizeof(pid));

				igt_assert_eq(ret, test[i].ret);
				if (!ret)
					close(debugfd);
			}
		}
		igt_waitchildren();
	}
	close(p1[0]);
	close(p1[1]);
	close(p2[0]);
	close(p2[1]);
#undef NUM_USER_TESTS
#undef P_APP
#undef P_GDB
}

/**
 * SUBTEST: basic-close
 * Functionality: attach
 * Description:
 *	Test whether eudebug can be reattached after closure.
 */
static void test_close(int fd)
{
	struct prelim_v2_drm_xe_eudebug_connect param = { 0,  };
	int debug_fd1, debug_fd2;
	int fd2, target_fd = -1;
	pid_t *pid;

	pid = mmap(NULL, sizeof(pid_t), PROT_WRITE,
		   MAP_SHARED | MAP_ANON, -1, 0);

	*pid = 0;

	/* get fresh unrelated pid */
	igt_fork(child, 1) {
		close(fd);

		fd = drm_open_driver(DRIVER_XE);
		*pid = getpid();

		/*
		 * Stay alive until the parent has taken a reference to our drm
		 * fd. Exiting here tears down the fd table first, and the
		 * /proc/<pid>/fdinfo scan below then reads back empty.
		 */
		sleep(3);
	}

	igt_until_timeout(3) {
		if (!*pid)
			continue;

		target_fd = xe_eudebug_fd_for_pid(*pid);
		break;
	}

	igt_assert_lte(0, target_fd);
	param.fd = target_fd;
	igt_assert_eq(__debug_connect(fd, &debug_fd1, &param), 0);
	igt_assert(debug_fd1 >= 0);
	igt_assert_eq(__debug_connect(fd, &debug_fd2, &param), -EBUSY);
	igt_assert_eq(debug_fd2, -1);

	close(debug_fd1);
	fd2 = drm_open_driver(DRIVER_XE);

	/* XXX FIXME the debugger is still on client so we get EBUSY */
	/* Try to close all refs for earlier disconnect */
	igt_assert_eq(__debug_connect(fd2, &debug_fd2, &param), 0);
	igt_assert(debug_fd2 >= 0);
	close(fd2);
	close(debug_fd2);

	igt_waitchildren();
}

/**
 * SUBTEST: basic-read-event
 * Functionality: events
 * Description:
 *	Synchronously exercise eu debugger event polling and reading.
 */
#define MAX_EVENT_SIZE (32 * 1024)
static void test_read_event(int fd)
{
	struct prelim_drm_xe_eudebug_event *event;
	struct xe_eudebug_debugger *d;
	struct xe_eudebug_client *c;
	struct pollfd p = { .events = POLLIN };
	struct xe_eudebug_private_data *data;

	event = calloc(1, MAX_EVENT_SIZE);
	igt_assert(event);

	data = xe_eudebug_private_data_create(CREATE_VM);
	c = xe_eudebug_client_create(fd, run_basic_client, data);
	d = xe_eudebug_debugger_create(fd, data);

	igt_assert_eq(xe_eudebug_debugger_attach(d, c), 0);
	igt_assert_eq(poll_event(d->fd, 500), 0);

	/* Negative read event - no events to read */
	event->len = MAX_EVENT_SIZE;
	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ;
	event->seqno = 0;
	igt_assert_eq(read_event(d->fd, event), -ETIMEDOUT);

	xe_eudebug_client_start(c);

	/* Positive read event - vm create */
	igt_assert_eq(poll_event(d->fd, 500), 1);
	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ;
	igt_assert_eq(read_event(d->fd, event), 0);
	igt_assert_eq(event->type, PRELIM_DRM_XE_EUDEBUG_EVENT_VM);
	igt_assert_eq(event->flags, PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE);

	/*
	 * Only Open & Close events are in this test.
	 * Wait for client to exit so that close event is generated.
	 */
	xe_eudebug_client_wait_done(c);
	igt_assert_eq(poll_event(d->fd, 500), 1);

	event->flags = 0;
	event->seqno = 0;

	/* Negative read event - bad event type */
	event->len = MAX_EVENT_SIZE;
	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_NONE;
	igt_assert_eq(read_event(d->fd, event), -EINVAL);

	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ;

	/* Negative read event - bad event len */
	event->len = 0;
	igt_assert_eq(read_event(d->fd, event), -EINVAL);
	igt_assert_eq(0, event->len);
	igt_assert_eq(0, event->seqno);

	/* Negative read event - bad event len */
	event->len = sizeof(*event) - 1;
	igt_assert_eq(read_event(d->fd, event), -EINVAL);
	igt_assert_eq(0, event->seqno);

	/* Negative read event - insufficient event len */
	event->len = sizeof(*event);
	igt_assert_eq(read_event(d->fd, event), -EMSGSIZE);
	/* event->len should now contain exact len */
	igt_assert_lt(sizeof(*event), event->len);
	igt_assert_eq(0, event->seqno);

	/* Negative read event - insufficient event len */
	event->len = event->len - 1;
	igt_assert_eq(read_event(d->fd, event), -EMSGSIZE);
	/* event->len should now contain exact len */
	igt_assert_lt(sizeof(*event), event->len);
	igt_assert_eq(0, event->seqno);

	/* Negative read event - non zero seqno */
	event->len = MAX_EVENT_SIZE;
	event->flags = 0;
	event->seqno = 0xfaa1;
	igt_assert_eq(read_event(d->fd, event), -EINVAL);

	/* Positive read event - vm destroy */
	event->seqno = 0;
	igt_assert_eq(read_event(d->fd, event), 0);
	igt_assert_eq(event->type, PRELIM_DRM_XE_EUDEBUG_EVENT_VM);
	igt_assert_eq(event->flags, PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY);

	fcntl(d->fd, F_SETFL, fcntl(d->fd, F_GETFL) | O_NONBLOCK);
	igt_assert(fcntl(d->fd, F_GETFL) & O_NONBLOCK);

	/* Negative read event - no events to read in non blocking mode */
	igt_assert_eq(poll_event(d->fd, 500), 0);
	event->len = MAX_EVENT_SIZE;
	event->flags = 0;
	event->seqno = 0;
	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ;
	igt_assert_eq(__read_event(d->fd, event), -EAGAIN);

	xe_eudebug_client_stop(c);

	/*
	 * Negative read event - no client process. Its exit released the
	 * target drm file, which detaches the debugger.
	 */
	p.fd = d->fd;
	igt_assert_eq(poll(&p, 1, 500), 1);
	igt_assert(p.revents & POLLHUP);
	igt_assert_eq(__read_event(d->fd, event), -ENOTCONN);

	xe_eudebug_debugger_destroy(d);
	xe_eudebug_client_destroy(c);
	xe_eudebug_private_data_destroy(data);

	free(event);
}

/**
 * SUBTEST: basic-client
 * Functionality: attach
 * Description:
 *	Attach the debugger to process which opens xe drm client, creates
 *	and destroys a few vms and closes the client.
 *
 * SUBTEST: basic-client-th
 * Functionality: attach
 * Description:
 *	Create client basic resources (vms) in multiple threads
 *
 * SUBTEST: multiple-sessions
 * Functionality: multisessions
 * Description:
 *	Simultaneously attach many debuggers to many processes.
 *	Each process opens and closes xe drm client and creates few resources.
 *
 * SUBTEST: basic-exec-queues
 * Functionality: exec queues events
 * Description:
 *	Attach the debugger to process which creates and destroys a few exec-queues.
 *
 * SUBTEST: basic-vm-bind
 * Functionality: VM bind event
 * Description:
 *	Attach the debugger to a process that adds and removes vm debug data.
 *
 * SUBTEST: basic-vm-bind-vm-destroy
 * Functionality: VM bind event
 * Description:
 *	Attach the debugger to a process that adds vm debug data, and destroys the vm without
 *	removing debug data. Make sure that we don't get debug data remove events.
 *
 * SUBTEST: multigpu-basic-client
 * Mega feature: MultiGPU
 * Functionality: attach multiGPU
 * Description:
 *	Attach the debugger to process which opens and closes xe drm client on all Xe devices.
 *
 * SUBTEST: multigpu-basic-client-many
 * Mega feature: MultiGPU
 * Functionality: attach multiGPU
 * Description:
 *	Simultaneously attach many debuggers to many processes on all Xe devices.
 *	Each process opens and closes xe drm client and creates few resources.
 */

static void test_basic_sessions(int fd, uint64_t flags, int count, bool match_opposite)
{
	struct xe_eudebug_private_data *data;
	struct xe_eudebug_session **s;
	int i;

	s = calloc(count, sizeof(*s));

	igt_assert(s);

	data = xe_eudebug_private_data_create(flags);

	for (i = 0; i < count; i++)
		s[i] = xe_eudebug_session_create(fd, run_basic_client, NULL, data);

	for (i = 0; i < count; i++)
		xe_eudebug_session_run(s[i]);

	for (i = 0; i < count; i++)
		xe_eudebug_session_check(s[i], match_opposite, 0);

	for (i = 0; i < count; i++)
		xe_eudebug_session_destroy(s[i]);

	xe_eudebug_private_data_destroy(data);
}

/**
 * SUBTEST: basic-vm-bind-discovery
 * Functionality: VM bind event
 * Description:
 *	Attach the debugger to a process that performs vm-bind before attaching
 *	and check if the discovery process reports it.
 *
 * SUBTEST: basic-vm-bind-vm-destroy-discovery
 * Functionality: VM bind event
 * Description:
 *	Attach the debugger to a process that performs vm bind, and destroys
 *	the vm without unbinding before attaching. Make sure that we don't get
 *	any bind/unbind and vm create/destroy events.
 */
static void test_basic_discovery(int fd, uint64_t flags, bool match_opposite)
{
	struct xe_eudebug_debugger *d;
	struct xe_eudebug_session *s;
	struct xe_eudebug_private_data *data;
	struct xe_eudebug_client *c;

	data = xe_eudebug_private_data_create(flags | TEST_DISCOVERY);
	s = xe_eudebug_session_create(fd, run_basic_client, NULL, data);

	c = s->client;
	d = s->debugger;

	xe_eudebug_client_start(c);
	xe_eudebug_debugger_wait_stage(s, STAGE_PRE_DEBUG_RESOURCES_DONE);

	igt_assert_eq(xe_eudebug_debugger_attach(d, c), 0);
	xe_eudebug_debugger_start_worker(d);

	/* give the worker time to do it's job */
	sleep(2);
	xe_eudebug_debugger_signal_stage(d, STAGE_DISCOVERY_DONE);

	xe_eudebug_client_wait_done(c);

	xe_eudebug_debugger_stop_worker(d);

	xe_eudebug_event_log_print(d->log, true);
	xe_eudebug_event_log_print(c->log, true);

	xe_eudebug_session_check(s, match_opposite, 0);
	xe_eudebug_session_destroy(s);
	xe_eudebug_private_data_destroy(data);
}

#define RESOURCE_COUNT 16
#define DISCOVERY_SIGINT		(1 << 4)
static void run_discovery_client(struct xe_eudebug_client *c)
{
	int i;

	srand(getpid());

	for (i = 0; i < RESOURCE_COUNT; i++) {
		struct drm_xe_engine_class_instance *hwe = NULL;

		/* Get first */
		xe_eudebug_for_each_engine(c->fd, hwe)
			break;

		igt_assert(hwe);

		/*
		 * Give the debugger a break in the event stream every other
		 * round, that allows to read discovery and detach in quiet.
		 */
		if (random() % 2 == 0)
			sleep(1);

		for (int j = 0; j < RESOURCE_COUNT; j++) {
			uint32_t vm = xe_eudebug_client_vm_create(c,
								  XE_EUDEBUG_VM_FLAGS, 0);
			struct drm_xe_ext_set_property eq_ext = {
				.base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY,
				.property = PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG,
				.value = PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE,
			};
			struct drm_xe_exec_queue_create create = {
				.width = 1,
				.num_placements = 1,
				.vm_id = vm,
				.instances = to_user_pointer(hwe),
				.extensions = to_user_pointer(&eq_ext),
			};

			xe_eudebug_client_exec_queue_create(c, &create);

			/* Have destroys as well as creates race the discovery */
			if (j % 2) {
				xe_eudebug_client_exec_queue_destroy(c, &create);
				xe_eudebug_client_vm_destroy(c, vm);
			}
		}
	}
}

/*
 * run_discovery_client() creates a VM and an exec queue per pair, and
 * destroys every other pair.
 */
#define DISCOVERY_PAIRS (RESOURCE_COUNT * RESOURCE_COUNT)
#define DISCOVERY_CLIENT_EVENTS (2 * DISCOVERY_PAIRS + 2 * (DISCOVERY_PAIRS / 2))
#define DISCOVERY_ALIVE (2 * (DISCOVERY_PAIRS / 2))

struct discovery_race {
	struct xe_eudebug_client *client;
	struct xe_eudebug_debugger *debugger;
	pthread_t thread;
	bool primary;
	bool sigint;
	uint64_t events;
};

static bool discovery_target_killed(struct discovery_race *r)
{
	return r->sigint && READ_ONCE(r->client->done);
}

/*
 * Walk the events of one attach of @d in seqno order. Whatever the debugger
 * missed before attaching is replayed by discovery, so it must never
 * see a resource destroyed that it has not seen created, nor one
 * created twice. Returns the number of resources left alive.
 */
static int discovery_check_balance(struct xe_eudebug_debugger *d)
{
	struct {
		uint16_t type;
		uint64_t handle;
	} live[DISCOVERY_CLIENT_EVENTS];
	struct prelim_drm_xe_eudebug_event *e = NULL;
	int n = 0;

	xe_eudebug_for_each_event(e, d->log) {
		uint64_t handle;
		int i;

		if (e->type == PRELIM_DRM_XE_EUDEBUG_EVENT_VM)
			handle = ((struct prelim_drm_xe_eudebug_event_vm *)e)->vm_handle;
		else if (e->type == PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE)
			handle = ((struct prelim_drm_xe_eudebug_event_exec_queue *)e)->exec_queue_handle;
		else
			continue;

		for (i = 0; i < n; i++)
			if (live[i].type == e->type && live[i].handle == handle)
				break;

		if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
			xe_eudebug_assert_f(d, i == n, "seqno %llu: type %u handle %" PRIu64
					    " created twice\n", e->seqno, e->type, handle);
			igt_assert_lt(n, DISCOVERY_CLIENT_EVENTS);
			live[n].type = e->type;
			live[n].handle = handle;
			n++;
		} else if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY) {
			xe_eudebug_assert_f(d, i < n, "seqno %llu: type %u handle %" PRIu64
					    " destroyed without create\n", e->seqno, e->type, handle);
			live[i] = live[--n];
		}
	}

	return n;
}

/**
 * SUBTEST: discovery-%s
 * Functionality: event discovery
 * Description: Race discovery against %arg[1] and the debugger dettach.
 *
 * arg[1]:
 *
 * @race:		resources creation and destruction
 * @race-sigint:	resources creation and destruction with client interruption
 */
static void *discovery_race_thread(void *data)
{
	struct discovery_race *r = data;
	struct xe_eudebug_debugger *d = r->debugger;
	const int tries = 100;
	uint64_t base, events;
	int ret, alive;

	for (int try = 0; try < tries; try++) {
		/* Only one debugger can be attached to a client at a time */
		ret = xe_eudebug_debugger_attach(d, r->client);
		if (ret == -EBUSY) {
			usleep(100000);
			continue;
		}

		if (ret && discovery_target_killed(r))
			break;

		igt_assert_eq(ret, 0);

		events = 0;
		alive = 0;

		/* Either detach while discovery may still run, or read some events */
		if (random() % 2) {
			int max_worker_waits = 30;

			base = READ_ONCE(d->event_count);
			xe_eudebug_debugger_start_worker(d);

			/*
			 * Thread can starve for more than one second. Make
			 * sure we get at least one event before stopping.
			 */
			while (READ_ONCE(d->event_count) == base &&
			       !discovery_target_killed(r) && --max_worker_waits) {
				if (r->sigint)
					usleep(100000);
				else
					sleep(1);
			}

			xe_eudebug_debugger_stop_worker(d);

			events = READ_ONCE(d->event_count) - base;
			igt_assert(events || discovery_target_killed(r));
			igt_assert_lte(events, DISCOVERY_CLIENT_EVENTS);

			alive = discovery_check_balance(d);
			igt_debug("Events read: %" PRIu64 ", resources alive: %d\n",
				  events, alive);
		}

		xe_eudebug_debugger_detach(d);
		xe_eudebug_event_log_reset(d->log);

		/* The client is about done, the primary reads the rest */
		if (alive == DISCOVERY_ALIVE)
			break;
	}

	/* Primary reads everything the client did in one go */
	if (!r->primary || discovery_target_killed(r))
		return NULL;

	while ((ret = xe_eudebug_debugger_attach(d, r->client)) == -EBUSY)
		usleep(100000);

	if (ret && discovery_target_killed(r))
		return NULL;

	igt_assert_eq(ret, 0);

	base = READ_ONCE(d->event_count);
	xe_eudebug_debugger_start_worker(d);
	xe_eudebug_client_wait_done(r->client);

	/* Events are queued by the ioctls, the worker drains them on stop */
	xe_eudebug_debugger_stop_worker(d);
	xe_eudebug_debugger_detach(d);

	r->events = READ_ONCE(d->event_count) - base;

	return NULL;
}

static void test_race_discovery(int fd, uint64_t flags, int clients)
{
	const int debuggers_per_client = 3;
	int count = clients * debuggers_per_client;
	struct discovery_race *races, *r;
	struct timespec t = {};
	int i;

	races = calloc(count, sizeof(*races));
	igt_assert(races);

	for (i = 0; i < count; i++) {
		r = &races[i];
		r->primary = !(i % debuggers_per_client);
		r->sigint = flags & DISCOVERY_SIGINT;
		r->client = r->primary ?
			xe_eudebug_client_create(fd, run_discovery_client, NULL) :
			races[i - i % debuggers_per_client].client;
		r->debugger = xe_eudebug_debugger_create(fd, NULL);
	}

	for (i = 0; i < count; i++) {
		if (races[i].primary)
			xe_eudebug_client_start(races[i].client);

		pthread_create(&races[i].thread, NULL, discovery_race_thread, &races[i]);
	}

	if (flags & DISCOVERY_SIGINT) {
		sleep(2);
		xe_eudebug_client_kill(races[0].client, SIGINT);
	}

	for (i = 0; i < count; i++) {
		igt_assert_eq(clock_gettime(CLOCK_REALTIME, &t), 0);
		t.tv_sec += XE_EUDEBUG_DEFAULT_TIMEOUT_SEC;
		igt_assert_eq(pthread_timedjoin_np(races[i].thread, NULL, &t), 0);
	}

	for (i = 0; i < count; i++) {
		r = &races[i];
		if (!r->primary || discovery_target_killed(r))
			continue;

		/*
		 * The primary attaches with the client part way through, so
		 * the events it reads depend on timing. What it ends up
		 * with must match what the client left behind.
		 */
		igt_assert_eq(r->client->seqno - 1, DISCOVERY_CLIENT_EVENTS);
		igt_assert_lte(r->events, DISCOVERY_CLIENT_EVENTS);
		igt_assert_eq(discovery_check_balance(r->debugger), DISCOVERY_ALIVE);
	}

	for (i = 0; i < count; i++)
		xe_eudebug_debugger_destroy(races[i].debugger);

	for (i = 0; i < count; i++)
		if (races[i].primary)
			xe_eudebug_client_destroy(races[i].client);

	free(races);
}

typedef void (*client_run_t)(struct xe_eudebug_client *);

static void test_client_with_trigger(int fd, uint64_t flags, int count,
				     client_run_t client_fn, int type,
				     xe_eudebug_trigger_fn trigger_fn,
				     struct drm_xe_engine_class_instance *hwe,
				     bool match_opposite, uint32_t event_filter)
{
	struct xe_eudebug_private_data *data;
	struct xe_eudebug_session **s;
	int i;

	s = calloc(count, sizeof(*s));

	igt_assert(s);

	data = xe_eudebug_private_data_create(flags);
	data->hwe = hwe;

	for (i = 0; i < count; i++)
		s[i] = xe_eudebug_session_create(fd, client_fn, NULL, data);

	if (trigger_fn)
		for (i = 0; i < count; i++)
			xe_eudebug_debugger_add_trigger(s[i]->debugger, type, trigger_fn);

	for (i = 0; i < count; i++)
		xe_eudebug_debugger_add_trigger(s[i]->debugger, PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
						xe_eudebug_ack_ufence_trigger);

	for (i = 0; i < count; i++)
		xe_eudebug_session_run(s[i]);

	for (i = 0; i < count; i++)
		xe_eudebug_session_check(s[i], match_opposite, event_filter);

	for (i = 0; i < count; i++)
		xe_eudebug_session_destroy(s[i]);

	xe_eudebug_private_data_destroy(data);
}

struct thread_fn_args {
	struct xe_eudebug_client *client;
};

static void *basic_client_th(void *data)
{
	struct thread_fn_args *f = data;
	struct xe_eudebug_client *c = f->client;
	uint32_t *vms;
	int i, num_vms;

	igt_assert(c->fd);

	num_vms = 2 + rand() % 16;
	vms = calloc(num_vms, sizeof(*vms));
	igt_assert(vms);
	igt_debug("Create %d client vms\n", num_vms);

	for (i = 0; i < num_vms; i++)
		vms[i] = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);

	for (i = 0; i < num_vms; i++)
		xe_eudebug_client_vm_destroy(c, vms[i]);

	free(vms);

	return NULL;
}

static void run_basic_client_th(struct xe_eudebug_client *c)
{
	struct thread_fn_args *args;
	int i, num_threads;
	pthread_t *threads;

	args = calloc(1, sizeof(*args));
	igt_assert(args);

	num_threads = 2 + random() % 16;
	igt_debug("Run on %d threads\n", num_threads);
	threads = calloc(num_threads, sizeof(*threads));
	igt_assert(threads);

	args->client = c;

	for (i = 0; i < num_threads; i++)
		pthread_create(&threads[i], NULL, basic_client_th, args);

	for (i = 0; i < num_threads; i++)
		pthread_join(threads[i], NULL);

	free(args);
	free(threads);
}

static void test_basic_sessions_th(int fd, uint64_t flags, int num_clients, bool match_opposite)
{
	test_client_with_trigger(fd, flags, num_clients, run_basic_client_th, 0, NULL, NULL,
				 match_opposite, 0);
}

static void vm_access_client(struct xe_eudebug_client *c)
{
	struct xe_eudebug_private_data *data = c->data;
	struct drm_xe_engine_class_instance *hwe = data->hwe;
	uint32_t vm_flags = XE_EUDEBUG_VM_FLAGS;
	uint32_t bo_placement;
	struct bind_list *bl;
	uint32_t vm;
	int i, j;

	igt_debug("Using %s\n", xe_engine_class_string(hwe->engine_class));

	vm_flags |= (data->flags & TEST_FAULTABLE) ? DRM_XE_VM_CREATE_FLAG_FAULT_MODE : 0;
	vm = xe_eudebug_client_vm_create(c, vm_flags, 0);

	if (data->flags & VM_BIND_OP_MAP_USERPTR)
		bo_placement = 0;
	else
		bo_placement = vram_if_possible(c->fd, hwe->gt_id);

	for (j = 0; j < 5; j++) {
		unsigned int target_size = MIN_BO_SIZE * (1 << j);

		bl = create_bind_list(c->fd, bo_placement, vm, 4, target_size);
		do_bind_list(c, bl, true);

		for (i = 0; i < bl->n; i++)
			xe_eudebug_client_wait_stage(c, bl->bind_ops[i * 2].addr);

		free_bind_list(c, bl);
	}
	xe_eudebug_client_vm_destroy(c, vm);
}

#define VM_ACCESS_READ 0
#define VM_ACCESS_WRITE 1
#define VM_ACCESS_BUCKETS 32
#define VM_ACCESS_LATENCY_PROBES 64

struct vm_access_stat {
	uint64_t ops;
	uint64_t bytes;
	uint64_t nsec;
	uint64_t min_nsec;
	uint64_t max_nsec;
};

/*
 * Accessed from the debugger threads of all the sessions of one subtest,
 * accumulated per transfer size so that the smallest bucket (a single
 * qword) shows the vm_open access latency and the largest ones the
 * achievable bandwidth.
 */
static struct {
	pthread_mutex_t lock;
	struct vm_access_stat rw[2][VM_ACCESS_BUCKETS];
} vm_access_stats = { .lock = PTHREAD_MUTEX_INITIALIZER };

static void vm_access_stats_reset(void)
{
	pthread_mutex_lock(&vm_access_stats.lock);
	memset(vm_access_stats.rw, 0, sizeof(vm_access_stats.rw));
	pthread_mutex_unlock(&vm_access_stats.lock);
}

static void vm_access_stats_add(int dir, uint64_t bytes, uint64_t nsec)
{
	struct vm_access_stat *s;
	unsigned int bucket;

	if (!bytes)
		return;

	bucket = 63 - __builtin_clzll(bytes);
	if (bucket >= VM_ACCESS_BUCKETS)
		bucket = VM_ACCESS_BUCKETS - 1;

	pthread_mutex_lock(&vm_access_stats.lock);
	s = &vm_access_stats.rw[dir][bucket];
	s->ops++;
	s->bytes += bytes;
	s->nsec += nsec;
	if (!s->min_nsec || nsec < s->min_nsec)
		s->min_nsec = nsec;
	if (nsec > s->max_nsec)
		s->max_nsec = nsec;
	pthread_mutex_unlock(&vm_access_stats.lock);
}

#define vm_access_timed(_ret, _dir, _len, _call) do {			\
		struct timespec _t = {};				\
									\
		igt_nsec_elapsed(&_t);					\
		(_ret) = (_call);					\
		vm_access_stats_add((_dir), (_len),			\
				    igt_nsec_elapsed(&_t));		\
	} while (0)

static void vm_access_stats_report(const char *name)
{
	static const char * const dir_str[] = { "read", "write" };
	unsigned int dir, bucket;

	for (dir = 0; dir < ARRAY_SIZE(dir_str); dir++)
		for (bucket = 0; bucket < VM_ACCESS_BUCKETS; bucket++) {
			struct vm_access_stat *s = &vm_access_stats.rw[dir][bucket];

			if (!s->ops || !s->nsec)
				continue;

			igt_info("%s: vm_open %-5s %8"PRIu64" B x %4"PRIu64": %9.1f MiB/s, latency avg %8.1f us, min %8.1f us, max %8.1f us\n",
				 name, dir_str[dir], s->bytes / s->ops, s->ops,
				 (double)s->bytes * 1e9 / s->nsec / (1024 * 1024),
				 s->nsec / 1e3 / s->ops,
				 s->min_nsec / 1e3,
				 s->max_nsec / 1e3);
		}
}

struct vm_access_mismatch {
	uint64_t count;
	uint64_t inverted;
	uint64_t first;
	uint64_t last;
};

static void vm_access_mismatch_scan(const uint8_t *got, const uint8_t *expected,
				    uint64_t len, struct vm_access_mismatch *m)
{
	uint64_t i;

	memset(m, 0, sizeof(*m));

	for (i = 0; i < len; i++) {
		if (got[i] == expected[i])
			continue;

		if (!m->count)
			m->first = i;
		m->last = i;
		m->count++;

		if (got[i] == (uint8_t)~expected[i])
			m->inverted++;
	}
}

static void vm_access_mismatch_print(const char *what, uint64_t va,
				     const struct vm_access_mismatch *m)
{
	if (!m->count) {
		igt_warn("%s: no mismatch\n", what);
		return;
	}

	igt_warn("%s: %" PRIu64 " bad, %" PRIu64 " inverted, va 0x%" PRIx64 "-0x%" PRIx64 "\n",
		 what, m->count, m->inverted, va + m->first, va + m->last);
}

/*
 * Describe where @got differs from @expected over [va, va + len), then read
 * the range back again, unaligned and page aligned, to tell a bad read apart
 * from bad contents.
 */
static void vm_access_report_mismatch(int fd, const char *what, uint64_t va,
				      uint64_t len, const uint8_t *got,
				      const uint8_t *expected)
{
	struct vm_access_mismatch m, again;
	char got_hex[64] = "", expected_hex[64] = "";
	uint64_t start, end, lo, hi, i;
	uint8_t *buf;
	ssize_t r;

	vm_access_mismatch_scan(got, expected, len, &m);

	igt_warn("%s mismatch: va 0x%" PRIx64 ", len %" PRIu64 "\n", what, va, len);
	vm_access_mismatch_print("  read", va, &m);
	if (!m.count)
		return;

	start = m.first > 8 ? m.first - 8 : 0;
	end = min_t(uint64_t, start + 16, len);
	for (i = start; i < end; i++) {
		sprintf(got_hex + 3 * (i - start), " %02x", got[i]);
		sprintf(expected_hex + 3 * (i - start), " %02x", expected[i]);
	}
	igt_warn("  from va 0x%" PRIx64 " got     %s\n", va + start, got_hex);
	igt_warn("  from va 0x%" PRIx64 " expected%s\n", va + start, expected_hex);

	buf = malloc(len);
	igt_assert(buf);

	r = pread(fd, buf, len, va);
	igt_warn("  unaligned reread returned %zd\n", r);
	if (r == len) {
		vm_access_mismatch_scan(buf, expected, len, &again);
		vm_access_mismatch_print("  unaligned reread", va, &again);
	}
	free(buf);

	start = ALIGN_DOWN(va + m.first, PAGE_SIZE);
	end = ALIGN(va + m.last + 1, PAGE_SIZE);
	buf = malloc(end - start);
	igt_assert(buf);

	r = pread(fd, buf, end - start, start);
	igt_warn("  page aligned reread of va 0x%" PRIx64 "-0x%" PRIx64 " returned %zd\n",
		 start, end, r);
	if (r == end - start) {
		/* only the bytes within [va, va + len) have expected values */
		lo = max_t(uint64_t, start, va);
		hi = min_t(uint64_t, end, va + len);
		vm_access_mismatch_scan(buf + (lo - start), expected + (lo - va),
					hi - lo, &again);
		vm_access_mismatch_print("  page aligned reread", lo, &again);
	}
	free(buf);
}

static void debugger_test_vma(struct xe_eudebug_debugger *d,
			      uint64_t vm_handle,
			      uint64_t va_start,
			      uint64_t va_length)
{
	struct prelim_drm_xe_eudebug_vm_open vo = { 0, };
	uint64_t *v1, *v2;
	uint64_t items = va_length / sizeof(uint64_t);
	uint64_t offset, j;
	int fd;
	int r, i;

	v1 = malloc(va_length);
	igt_assert(v1);
	v2 = malloc(va_length);
	igt_assert(v2);

	vo.vm_handle = vm_handle;

	fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
	igt_assert_lte(0, fd);

	vm_access_timed(r, VM_ACCESS_READ, va_length,
			pread(fd, v1, va_length, va_start));
	igt_assert_eq(r, va_length);

	for (i = 0; i < items; i++)
		igt_assert_eq(v1[i], va_start + i);

	/*
	 * Random unaligned offset within the vm. Read into a separate buffer
	 * poisoned with the complement of the expected contents, so that
	 * bytes left unfilled by the read cannot pass the check.
	 */
	offset = 1 + random() % (va_length / 2);
	for (j = 0; j < va_length - offset; j++)
		((uint8_t *)v2)[j] = ~((uint8_t *)v1)[offset + j];

	vm_access_timed(r, VM_ACCESS_READ, va_length - offset,
			pread(fd, v2, va_length - offset, va_start + offset));
	igt_assert_eq(r, va_length - offset);
	if (memcmp(v2, (uint8_t *)v1 + offset, va_length - offset)) {
		vm_access_report_mismatch(fd, "unaligned read", va_start + offset,
					  va_length - offset, (uint8_t *)v2,
					  (uint8_t *)v1 + offset);
		igt_assert_f(false, "unaligned read of va 0x%" PRIx64 ", len %" PRIu64 " mismatch\n",
			     va_start + offset, va_length - offset);
	}

	for (i = 0; i < items; i++)
		v1[i] = va_start + i + 1;

	vm_access_timed(r, VM_ACCESS_WRITE, offset,
			pwrite(fd, v1, offset, va_start));
	igt_assert_eq(r, offset);

	vm_access_timed(r, VM_ACCESS_WRITE, va_length - offset,
			pwrite(fd, (char *)v1 + offset, va_length - offset,
			       va_start + offset));
	igt_assert_eq(r, va_length - offset);

	lseek(fd, va_start, SEEK_SET);
	vm_access_timed(r, VM_ACCESS_READ, va_length,
			read(fd, v2, va_length));
	igt_assert_eq(r, va_length);

	for (i = 0; i < items; i++)
		igt_assert_eq(v1[i], v2[i]);

	/*
	 * Single qword accesses at random offsets, to get at the access
	 * latency without the transfer size dominating it. The value
	 * written back is the one just read, so that the client side
	 * check of the buffer contents still holds.
	 */
	for (i = 0; i < VM_ACCESS_LATENCY_PROBES; i++) {
		uint64_t v;

		offset = (random() % items) * sizeof(v);

		vm_access_timed(r, VM_ACCESS_READ, sizeof(v),
				pread(fd, &v, sizeof(v), va_start + offset));
		igt_assert_eq(r, sizeof(v));
		igt_assert_eq(v, va_start + offset / sizeof(v) + 1);

		vm_access_timed(r, VM_ACCESS_WRITE, sizeof(v),
				pwrite(fd, &v, sizeof(v), va_start + offset));
		igt_assert_eq(r, sizeof(v));
	}

	fsync(fd);

	close(fd);
	free(v1);
	free(v2);
}

static void vm_trigger(struct xe_eudebug_debugger *d,
		       struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;

		igt_debug("vm bind op event received with ref %lld, addr 0x%llx, range 0x%llx\n",
			  eo->vm_bind_ref_seqno,
			  eo->addr,
			  eo->range);

		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);
		igt_assert(eb);

		debugger_test_vma(d, eb->vm_handle,
				  eo->addr, eo->range);
		xe_eudebug_debugger_signal_stage(d, eo->addr);
	}
}

/**
 * SUBTEST: basic-vm-access
 * Functionality: VM access
 * Description:
 *      Exercise XE_EUDEBUG_VM_OPEN with pread and pwrite into the
 *      vm fd, concerning many different offsets inside the vm,
 *      and many virtual addresses of the vm_bound object.
 *
 * SUBTEST: basic-vm-access-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *      Fault variation of test basic-vm-access.
 *
 * SUBTEST: basic-vm-access-userptr
 * Functionality: VM access
 * Description:
 *      Exercise XE_EUDEBUG_VM_OPEN with pread and pwrite into the
 *      vm fd, concerning many different offsets inside the vm,
 *      and many virtual addresses of the vm_bound object, but backed
 *      by userptr.
 *
 * SUBTEST: basic-vm-access-userptr-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *      Fault variation of test basic-vm-access-userptr.
 */
static void test_vm_access(int fd, uint64_t flags, int num_clients)
{
	struct drm_xe_engine_class_instance *hwe;

	igt_require(!(flags & TEST_FAULTABLE) || !xe_supports_faults(fd));

	xe_eudebug_for_each_engine(fd, hwe) {
		vm_access_stats_reset();

		test_client_with_trigger(fd, flags, num_clients,
					 vm_access_client,
					 PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					 vm_trigger, hwe,
					 false,
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_OP_DEBUG_DATA |
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE);

		vm_access_stats_report(xe_engine_class_string(hwe->engine_class));
	}
}

static void debugger_test_vma_parameters(struct xe_eudebug_debugger *d,
					 uint64_t vm_handle,
					 uint64_t va_start,
					 uint64_t va_length)
{
	struct prelim_drm_xe_eudebug_vm_open vo = { 0, };
	uint64_t *v;
	uint64_t items = va_length / sizeof(uint64_t);
	int fd;
	int r, i;

	v = malloc(va_length);
	igt_assert(v);

	/* Negative VM open - bad vm handle */
	vo.vm_handle = vm_handle + 123;
	fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
	igt_assert_lt(fd, 0);

	/* Positive VM open */
	vo.vm_handle = vm_handle;
	fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
	igt_assert_lte(0, fd);

	/* Negative pread - bad fd */
	r = pread(fd + 123, v, va_length, va_start);
	igt_assert_lt(r, 0);

	/* Negative pread - bad va_start */
	r = pread(fd, v, va_length, 0);
	igt_assert_lt(r, 0);

	/* Negative pread - bad va_start */
	r = pread(fd, v, va_length, va_start - 1);
	igt_assert_lt(r, 0);

	/* Positive pread - zero va_length */
	r = pread(fd, v, 0, va_start);
	igt_assert_eq(r, 0);

	/* Negative pread - out of range */
	r = pread(fd, v, va_length + 1, va_start);
	igt_assert_eq(r, va_length);

	/* Negative pread - bad va_start */
	r = pread(fd, v, 1, va_start + va_length);
	igt_assert_lt(r, 0);

	/* Positive pread - whole range */
	r = pread(fd, v, va_length, va_start);
	igt_assert_eq(r, va_length);

	/* Positive pread */
	r = pread(fd, v, 1, va_start + va_length - 1);
	igt_assert_eq(r, 1);

	for (i = 0; i < items; i++)
		igt_assert_eq(v[i], va_start + i);

	for (i = 0; i < items; i++)
		v[i] = va_start + i + 1;

	/* Negative pwrite - bad fd */
	r = pwrite(fd + 123, v, va_length, va_start);
	igt_assert_lt(r, 0);

	/* Negative pwrite - bad va_start */
	r = pwrite(fd, v, va_length, -1);
	igt_assert_lt(r, 0);

	/* Negative pwrite - zero va_start */
	r = pwrite(fd, v, va_length, 0);
	igt_assert_lt(r, 0);

	/* Negative pwrite - bad va_length */
	r = pwrite(fd, v, va_length + 1, va_start);
	igt_assert_eq(r, va_length);

	/* Positive pwrite - zero va_length */
	r = pwrite(fd, v, 0, va_start);
	igt_assert_eq(r, 0);

	/* Positive pwrite */
	r = pwrite(fd, v, va_length, va_start);
	igt_assert_eq(r, va_length);
	fsync(fd);

	close(fd);
	free(v);
}

static void vm_trigger_access_parameters(struct xe_eudebug_debugger *d,
					 struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;

		igt_debug("vm bind op event received with ref %lld, addr 0x%llx, range 0x%llx\n",
			  eo->vm_bind_ref_seqno,
			  eo->addr,
			  eo->range);

		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);
		igt_assert(eb);

		debugger_test_vma_parameters(d, eb->vm_handle, eo->addr,
					     eo->range);
		xe_eudebug_debugger_signal_stage(d, eo->addr);
	}
}

/**
 * SUBTEST: basic-vm-access-parameters
 * Functionality: VM access
 * Description:
 *      Check negative scenarios of VM_OPEN ioctl and pread/pwrite usage
 *      with bo backing storage.
 *
 * SUBTEST: basic-vm-access-parameters-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *	Fault variation of test basic-vm-access-parameters.
 *
 * SUBTEST: basic-vm-access-parameters-userptr
 * Functionality: VM access
 * Description:
 *      Check negative scenarios of VM_OPEN ioctl and pread/pwrite usage
 *      with userptr backing storage.
 *
 * SUBTEST: basic-vm-access-parameters-userptr-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *      Fault variation of test basic-vm-access-parameters-userptr.
 */
static void test_vm_access_parameters(int fd, uint64_t flags, int num_clients)
{
	struct drm_xe_engine_class_instance *hwe;

	igt_require(!(flags & TEST_FAULTABLE) || !xe_supports_faults(fd));

	xe_eudebug_for_each_engine(fd, hwe)
		test_client_with_trigger(fd, flags, num_clients,
					 vm_access_client,
					 PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					 vm_trigger_access_parameters, hwe,
					 false,
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_OP_DEBUG_DATA |
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE);
}

/*
 * Objects rewritten one at a time. The matrix object fits every start and
 * length combination below in one tiling. The others are rewritten from 4
 * bytes in with a single access. In vram the 24M and 48M ones normally end up
 * as a 16M and an 8M, and a 32M and a 16M buddy block, so that the copy
 * reaches a second block of at least 8M while not page aligned. The 80M one
 * crosses the 64M the eudebug vm access copies at a time instead. That split
 * falls 4 bytes into its second block, where the copy starts over from a page
 * aligned buffer.
 */
#define VM_ACCESS_ALIGN_MATRIX_SIZE	SZ_8M

static const unsigned int vm_access_align_sizes[] = {
	VM_ACCESS_ALIGN_MATRIX_SIZE,
	SZ_16M + SZ_8M,
	SZ_32M + SZ_16M,
	SZ_64M + SZ_16M,
};

/*
 * Two objects of different backing, bound back to back in separate vm binds
 * with nothing bound right below or above them.
 */
#define VM_ACCESS_ALIGN_PAIR_SIZE	SZ_1M

/*
 * From 16K up, vram is accessed with a gpu copy. It uses page copy mode only
 * when the length and both offsets are multiples of 256, and splits the copy
 * into chunks capped by a pitch picked from the length.
 */
#define VM_ACCESS_ALIGN_WINDOW		SZ_16K

static const uint32_t vm_access_align_starts[] = {
	0, 1, 255, 256, 257, PAGE_SIZE - 1,
};

static const uint32_t vm_access_align_lengths[] = {
	1, 255, 256, 257, PAGE_SIZE - 1, PAGE_SIZE,
	SZ_16K - 1, SZ_16K, SZ_16K + 1,
	65535, 65536, 65537,		/* pitch 1 chunk cap */
	131039,				/* pitch 1 chunk, then pitch 4 mid page */
	262140, 262144, 262148,		/* pitch 4 chunk cap */
};

/* bytes before and after the boundary between the pair */
static const struct {
	uint32_t before;
	uint32_t after;
} vm_access_align_crossings[] = {
	{ 1, 1 },
	{ 1, PAGE_SIZE - 1 },
	{ 255, 257 },
	{ PAGE_SIZE - 1, 1 },
	{ SZ_16K + 1, 3 },
	{ 3, SZ_16K + 1 },
	{ SZ_64K - 1, SZ_64K + 1 },
	{ VM_ACCESS_ALIGN_PAIR_SIZE - 1, VM_ACCESS_ALIGN_PAIR_SIZE - 1 },
};

/* bytes at the top of the pair for accesses running into the unbound range */
static const uint32_t vm_access_align_hole_lengths[] = {
	1, PAGE_SIZE - 1, SZ_16K + 1,
};

struct vm_access_align {
	int fd;
	uint64_t va_start;
	uint64_t va_end;
	uint8_t *wbuf;
	uint8_t *rbuf;
	/* a bit per byte, set while the byte holds the inverted pattern */
	uint8_t *gen;
	/* access with short reads and writes at the file position */
	bool fpos;
};

static unsigned int vm_access_align_gen(const struct vm_access_align *a,
					uint64_t va)
{
	const uint64_t i = va - a->va_start;

	return a->gen[i >> 3] >> (i & 7) & 1;
}

static void vm_access_align_flip(struct vm_access_align *a, uint64_t va)
{
	const uint64_t i = va - a->va_start;

	a->gen[i >> 3] ^= 1 << (i & 7);
}

static void vm_access_align_check(const struct vm_access_align *a,
				  const uint8_t *buf, uint64_t va, uint64_t len,
				  const char *what)
{
	uint64_t i, first;
	uint8_t *expected;

	for (i = 0; i < len; i++)
		if (buf[i] != vm_access_pattern(va + i, vm_access_align_gen(a, va + i)))
			break;

	if (i == len)
		return;

	first = i;
	expected = malloc(len);
	igt_assert(expected);

	for (i = 0; i < len; i++)
		expected[i] = vm_access_pattern(va + i, vm_access_align_gen(a, va + i));

	vm_access_report_mismatch(a->fd, what, va, len, buf, expected);

	igt_assert_f(false,
		     "%s: va 0x%" PRIx64 " (page offset %" PRIu64 "): 0x%02x, expected 0x%02x\n",
		     what, va + first, (va + first) & (PAGE_SIZE - 1),
		     buf[first], expected[first]);
}

/*
 * Read or write [va, va + len) with a single positioned call, or with short
 * calls of varying sizes advancing the file position. Returns the number of
 * bytes accessed before a call fails or returns nothing, or the result of that
 * call if no bytes were accessed.
 */
static ssize_t vm_access_align_io(struct vm_access_align *a, uint8_t *buf,
				  uint64_t len, uint64_t va, bool is_write)
{
	static const uint32_t pieces[] = {
		1, PAGE_SIZE - 3, SZ_16K + 5, 3, SZ_64K + 1,
	};
	uint64_t done = 0;
	unsigned int i;
	ssize_t r = 0;

	if (!a->fpos)
		return is_write ? pwrite(a->fd, buf, len, va) :
				  pread(a->fd, buf, len, va);

	igt_assert_eq_s64(lseek(a->fd, va, SEEK_SET), va);

	for (i = 0; done < len; i++) {
		const uint64_t n = min_t(uint64_t, len - done,
					 pieces[i % ARRAY_SIZE(pieces)]);

		r = is_write ? write(a->fd, buf + done, n) :
			       read(a->fd, buf + done, n);
		if (r <= 0)
			break;

		done += r;
	}

	igt_assert_eq_s64(lseek(a->fd, 0, SEEK_CUR), va + done);

	return done ? (ssize_t)done : r;
}

/*
 * Read back the page aligned window around @edge, so that the check does not
 * go through the same unaligned copy as the access it checks.
 */
static void vm_access_align_window(struct vm_access_align *a, uint64_t edge)
{
	const uint64_t len = min_t(uint64_t, VM_ACCESS_ALIGN_WINDOW,
				   a->va_end - a->va_start);
	uint64_t start = ALIGN_DOWN(edge, PAGE_SIZE);
	ssize_t r;

	start = max_t(uint64_t, start, a->va_start + PAGE_SIZE) - PAGE_SIZE;
	start = min_t(uint64_t, start, a->va_end - len);

	r = pread(a->fd, a->rbuf, len, start);
	igt_assert_eq_s64(r, len);
	vm_access_align_check(a, a->rbuf, start, len, "aligned window");
}

/*
 * Flip [start, start + len) to the other generation of the pattern and read it
 * back into a poisoned buffer, then check the windows around both ends.
 */
static void vm_access_align_fragment(struct vm_access_align *a, uint64_t start,
				     uint64_t len)
{
	const uint64_t end = start + len;
	/* also vary where the user buffer starts within a qword */
	uint8_t *wbuf = a->wbuf + (start & 7);
	uint8_t *rbuf = a->rbuf + (start & 7);
	uint64_t i;
	ssize_t r;

	igt_debug("alignment fragment: va 0x%" PRIx64 ", len %" PRIu64 "%s\n",
		  start, len, a->fpos ? ", at file position" : "");

	for (i = 0; i < len; i++) {
		wbuf[i] = vm_access_pattern(start + i,
					    !vm_access_align_gen(a, start + i));
		rbuf[i] = ~wbuf[i];
	}

	r = vm_access_align_io(a, wbuf, len, start, true);
	igt_assert_eq_s64(r, len);

	for (i = 0; i < len; i++)
		vm_access_align_flip(a, start + i);

	r = vm_access_align_io(a, rbuf, len, start, false);
	igt_assert_eq_s64(r, len);
	vm_access_align_check(a, rbuf, start, len, "fragment");

	vm_access_align_window(a, start);
	if (end < a->va_end)
		vm_access_align_window(a, end);
}

/*
 * Accesses running from the top of the pair into the unbound range above it
 * stop short at the top, and ones starting in the unbound range below it fail
 * without touching the pair.
 */
static void vm_access_align_holes(struct vm_access_align *a)
{
	unsigned int h;
	uint64_t i;
	ssize_t r;

	for (h = 0; h < ARRAY_SIZE(vm_access_align_hole_lengths); h++) {
		const uint64_t len = vm_access_align_hole_lengths[h];
		const uint64_t start = a->va_end - len;

		for (i = 0; i < len; i++) {
			a->wbuf[i] = vm_access_pattern(start + i,
						       !vm_access_align_gen(a, start + i));
			a->rbuf[i] = ~a->wbuf[i];
		}
		memset(a->wbuf + len, 0, PAGE_SIZE);

		r = pwrite(a->fd, a->wbuf, len + PAGE_SIZE, start);
		igt_assert_eq_s64(r, len);

		for (i = 0; i < len; i++)
			vm_access_align_flip(a, start + i);

		r = pread(a->fd, a->rbuf, len + PAGE_SIZE, start);
		igt_assert_eq_s64(r, len);
		vm_access_align_check(a, a->rbuf, start, len, "read into hole");

		vm_access_align_window(a, start);
	}

	errno = 0;
	r = pread(a->fd, a->rbuf, PAGE_SIZE, a->va_start - 1);
	igt_assert_eq(r, -1);
	igt_assert_eq(errno, EINVAL);

	errno = 0;
	r = pwrite(a->fd, a->wbuf, PAGE_SIZE, a->va_start - 1);
	igt_assert_eq(r, -1);
	igt_assert_eq(errno, EINVAL);

	vm_access_align_window(a, a->va_start);
}

/* Flip every run of bytes still holding the original pattern. */
static void vm_access_align_settle(struct vm_access_align *a)
{
	uint64_t start = a->va_start, end;

	while (start < a->va_end) {
		if (vm_access_align_gen(a, start)) {
			start++;
			continue;
		}

		end = start + 1;
		while (end < a->va_end && !vm_access_align_gen(a, end))
			end++;

		vm_access_align_fragment(a, start, end - start);
		start = end;
	}
}

static void debugger_test_vma_alignment(struct xe_eudebug_debugger *d,
					uint64_t vm_handle,
					uint64_t va_start,
					uint64_t va_length)
{
	struct prelim_drm_xe_eudebug_vm_open vo = { .vm_handle = vm_handle, };
	const bool pair = va_length == VM_ACCESS_ALIGN_PAIR_SIZE;
	struct vm_access_align a = {};
	unsigned int s, l, c;
	uint64_t pos;
	ssize_t r;

	if (pair) {
		/* the lower object is tested along with the upper one */
		if (va_start == BO_ADDR)
			return;

		va_start -= VM_ACCESS_ALIGN_PAIR_SIZE;
		va_length += VM_ACCESS_ALIGN_PAIR_SIZE;
	}

	a.va_start = va_start;
	a.va_end = va_start + va_length;
	a.wbuf = malloc(va_length + 8);
	igt_assert(a.wbuf);
	a.rbuf = malloc(va_length + 8);
	igt_assert(a.rbuf);
	a.gen = calloc(DIV_ROUND_UP(va_length, 8), 1);
	igt_assert(a.gen);

	a.fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
	igt_assert_lte(0, a.fd);

	r = pread(a.fd, a.rbuf, va_length, va_start);
	igt_assert_eq_s64(r, va_length);
	vm_access_align_check(&a, a.rbuf, va_start, va_length, "initial");

	if (pair) {
		const uint64_t boundary = va_start + VM_ACCESS_ALIGN_PAIR_SIZE;

		for (c = 0; c < ARRAY_SIZE(vm_access_align_crossings); c++) {
			a.fpos = c & 1;
			vm_access_align_fragment(&a,
						 boundary - vm_access_align_crossings[c].before,
						 vm_access_align_crossings[c].before +
						 vm_access_align_crossings[c].after);
		}
		a.fpos = false;

		vm_access_align_holes(&a);
		vm_access_align_settle(&a);
	} else if (va_length == VM_ACCESS_ALIGN_MATRIX_SIZE) {
		pos = va_start;
		for (s = 0; s < ARRAY_SIZE(vm_access_align_starts); s++) {
			for (l = 0; l < ARRAY_SIZE(vm_access_align_lengths); l++) {
				const uint64_t start = ALIGN(pos, PAGE_SIZE) +
					vm_access_align_starts[s];
				const uint64_t len = vm_access_align_lengths[l];

				igt_assert(start + len <= a.va_end);

				if (start > pos)
					vm_access_align_fragment(&a, pos, start - pos);

				vm_access_align_fragment(&a, start, len);
				pos = start + len;
			}
		}

		if (pos < a.va_end)
			vm_access_align_fragment(&a, pos, a.va_end - pos);
	} else {
		/* the whole object from 4 bytes in, with a single access */
		vm_access_align_fragment(&a, va_start, 4);
		vm_access_align_fragment(&a, va_start + 4, va_length - 4);
	}

	r = pread(a.fd, a.rbuf, va_length, va_start);
	igt_assert_eq_s64(r, va_length);
	vm_access_align_check(&a, a.rbuf, va_start, va_length, "final");

	for (pos = va_start; pos < a.va_end; pos++)
		igt_assert_f(vm_access_align_gen(&a, pos),
			     "va 0x%" PRIx64 " not rewritten\n", pos);

	close(a.fd);
	free(a.gen);
	free(a.rbuf);
	free(a.wbuf);
}

static void vm_trigger_access_alignment(struct xe_eudebug_debugger *d,
					struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;

		igt_debug("vm bind op event received with ref %lld, addr 0x%llx, range 0x%llx\n",
			  eo->vm_bind_ref_seqno,
			  eo->addr,
			  eo->range);

		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);
		igt_assert(eb);

		debugger_test_vma_alignment(d, eb->vm_handle, eo->addr, eo->range);
		xe_eudebug_debugger_signal_stage(d, eo->addr);
	}
}

static void vm_access_alignment_client(struct xe_eudebug_client *c)
{
	struct xe_eudebug_private_data *data = c->data;
	struct drm_xe_engine_class_instance *hwe = data->hwe;
	uint32_t vm_flags = XE_EUDEBUG_VM_FLAGS;
	uint32_t bo_placement, other_placement;
	struct bind_list *bl, *upper;
	uint32_t vm;
	int i;

	igt_debug("Using %s\n", xe_engine_class_string(hwe->engine_class));

	vm_flags |= (data->flags & TEST_FAULTABLE) ? DRM_XE_VM_CREATE_FLAG_FAULT_MODE : 0;
	vm = xe_eudebug_client_vm_create(c, vm_flags, 0);

	if (data->flags & VM_BIND_OP_MAP_USERPTR) {
		bo_placement = 0;
		other_placement = vram_if_possible(c->fd, hwe->gt_id);
	} else {
		bo_placement = vram_if_possible(c->fd, hwe->gt_id);
		other_placement = 0;
	}

	for (i = 0; i < ARRAY_SIZE(vm_access_align_sizes); i++) {
		bl = create_bind_list(c->fd, bo_placement, vm, 1,
				      vm_access_align_sizes[i]);
		bind_list_prime_bytes(c->fd, bl);
		do_bind_list(c, bl, true);

		xe_eudebug_client_wait_stage(c, bl->bind_ops[0].addr);

		free_bind_list(c, bl);
	}

	/*
	 * The upper object of the pair gets a vm bind of its own, so that the
	 * lower one is already bound when the debugger sees the upper one.
	 */
	bl = create_bind_list(c->fd, bo_placement, vm, 1,
			      VM_ACCESS_ALIGN_PAIR_SIZE);
	bind_list_prime_bytes(c->fd, bl);
	do_bind_list(c, bl, true);
	xe_eudebug_client_wait_stage(c, bl->bind_ops[0].addr);

	upper = create_bind_list(c->fd, other_placement, vm, 1,
				 VM_ACCESS_ALIGN_PAIR_SIZE);
	bind_list_place(upper, bl->bind_ops[0].addr + VM_ACCESS_ALIGN_PAIR_SIZE);
	bind_list_prime_bytes(c->fd, upper);
	do_bind_list(c, upper, true);
	xe_eudebug_client_wait_stage(c, upper->bind_ops[0].addr);

	free_bind_list(c, upper);
	free_bind_list(c, bl);

	xe_eudebug_client_vm_destroy(c, vm);
}

/**
 * SUBTEST: vm-access-alignment
 * Functionality: VM access
 * Description:
 *      Rewrite vm bound objects through XE_EUDEBUG_VM_OPEN in fragments
 *      starting at unaligned offsets, with lengths around the boundaries
 *      where the kernel changes how it copies or splits the access, across
 *      two objects bound back to back and into the unbound ranges around
 *      them, and check after each fragment that it reads back and that its
 *      neighbours are untouched.
 *
 * SUBTEST: vm-access-alignment-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *      Fault variation of test vm-access-alignment.
 *
 * SUBTEST: vm-access-alignment-userptr
 * Functionality: VM access
 * Description:
 *      Rewrite vm bound objects through XE_EUDEBUG_VM_OPEN in fragments
 *      starting at unaligned offsets, as in vm-access-alignment, but with
 *      userptr backing, except for the upper object of the back to back
 *      pair, which is a buffer object.
 *
 * SUBTEST: vm-access-alignment-userptr-faultable
 * Functionality: VM access with FAULTABLE_VM
 * Description:
 *      Fault variation of test vm-access-alignment-userptr.
 */
static void test_vm_access_alignment(int fd, unsigned int flags)
{
	struct drm_xe_engine_class_instance *hwe;

	igt_require(!(flags & TEST_FAULTABLE) || !xe_supports_faults(fd));

	xe_eudebug_for_each_engine(fd, hwe)
		test_client_with_trigger(fd, flags, 1,
					 vm_access_alignment_client,
					 PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					 vm_trigger_access_alignment, hwe,
					 false,
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_OP_DEBUG_DATA |
					 XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE);
}

#define STAGE_CLIENT_WAIT_ON_UFENCE_DONE 1337
#define STAGE_NO_ACK_READY_FOR_PARTIAL_ACK 1338
#define STAGE_NO_ACK_PARTIAL_ACK_DONE 1339
#define STAGE_NO_ACK_FINAL_ACK_DONE 1340

#define UFENCE_EVENT_COUNT_EXPECTED 4
#define UFENCE_EVENT_COUNT_MAX 100

struct ufence_bind {
	struct drm_xe_sync f;
	uint64_t addr;
	uint64_t range;
	uint64_t value;

	uint64_t pseudopath;
	char pathname[PATH_MAX];
	struct {
		uint64_t vm_sync;
	} *fence_data;
};

static void client_wait_ufences_timeout(struct xe_eudebug_client *c,
					struct ufence_bind *binds, int count)
{
	const int64_t default_fence_timeout_ns = 500 * NSEC_PER_MSEC;
	int64_t timeout_ns;
	int err;

	/* Ensure that wait on unacked ufence times out */
	for (int i = 0; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		timeout_ns = default_fence_timeout_ns;
		err = __xe_wait_ufence(c->fd,
				       &b->fence_data->vm_sync, b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, -ETIME);
		igt_assert_neq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("wait #%d blocked on ack\n", i);
	}

	/* Wait on fence timed out, now tell the debugger to ack */
	xe_eudebug_client_signal_stage(c, STAGE_CLIENT_WAIT_ON_UFENCE_DONE);

	/* Check that ack unblocks ufence */
	for (int i = 0; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		timeout_ns = XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC;
		err = __xe_wait_ufence(c->fd, &b->fence_data->vm_sync,
				       b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, 0);
		igt_assert_eq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("wait #%d completed\n", i);
	}
}

#define BINDS_WITH_UFENCE_RANGE 0x1000
#define BINDS_WITH_UFENCE_BASE_ADDR 0x100000

#define NO_ACK_HELD_COUNT 2

static void client_wait_ufences_no_ack(struct xe_eudebug_client *c,
				       uint32_t vm,
				       struct ufence_bind *binds, int count)
{
	const int64_t short_timeout_ns =
		SLOW_QUICK(500 * NSEC_PER_MSEC, NSEC_PER_USEC);
	const int64_t long_timeout_ns =
		XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC;
	int64_t timeout_ns;
	int err;

	igt_assert(count >= NO_ACK_HELD_COUNT);

	xe_eudebug_client_signal_stage(c, STAGE_NO_ACK_READY_FOR_PARTIAL_ACK);
	xe_eudebug_client_wait_stage(c, STAGE_NO_ACK_PARTIAL_ACK_DONE);

	for (int i = 0; i < count - NO_ACK_HELD_COUNT; i++) {
		struct ufence_bind *b = &binds[i];

		timeout_ns = long_timeout_ns;
		err = __xe_wait_ufence(c->fd, &b->fence_data->vm_sync, b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, 0);
		igt_assert_eq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("no-ack: wait #%d completed (was ACKed)\n", i);
	}

	for (int i = count - NO_ACK_HELD_COUNT; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		timeout_ns = short_timeout_ns;
		err = __xe_wait_ufence(c->fd, &b->fence_data->vm_sync, b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, -ETIME);
		igt_assert_neq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("no-ack: wait #%d blocked as expected (not ACKed)\n", i);
	}

	for (int i = count - NO_ACK_HELD_COUNT; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		err = __xe_vm_bind(c->fd, vm, 0, 0, 0, b->addr, b->range,
				   DRM_XE_VM_BIND_OP_UNMAP, 0, NULL, 0, 0, 0, 0);
		igt_assert_eq(err, -EBUSY);
		igt_debug("no-ack: unbind #%d denied with -EBUSY as expected\n", i);
	}

	xe_eudebug_client_signal_stage(c, STAGE_CLIENT_WAIT_ON_UFENCE_DONE);
	xe_eudebug_client_wait_stage(c, STAGE_NO_ACK_FINAL_ACK_DONE);

	for (int i = count - NO_ACK_HELD_COUNT; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		timeout_ns = long_timeout_ns;
		err = __xe_wait_ufence(c->fd, &b->fence_data->vm_sync, b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, 0);
		igt_assert_eq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("no-ack: wait #%d completed after delayed ACK\n", i);
	}
}
static struct ufence_bind *create_binds_with_ufence(int fd, int count)
{
	struct ufence_bind *binds;

	binds = calloc(count, sizeof(*binds));
	igt_assert(binds);

	for (int i = 0; i < count; i++) {
		struct ufence_bind *b = &binds[i];

		b->range = BINDS_WITH_UFENCE_RANGE;
		b->addr = BINDS_WITH_UFENCE_BASE_ADDR + b->range * i;
		b->fence_data = aligned_alloc(xe_get_default_alignment(fd),
					      sizeof(*b->fence_data));
		igt_assert(b->fence_data);
		memset(b->fence_data, 0, sizeof(*b->fence_data));

		b->f.type = DRM_XE_SYNC_TYPE_USER_FENCE;
		b->f.flags = DRM_XE_SYNC_FLAG_SIGNAL;
		b->f.addr = to_user_pointer(&b->fence_data->vm_sync);
		b->f.timeline_value = UFENCE_EVENT_COUNT_EXPECTED + i;
	}

	return binds;
}

static void destroy_binds_with_ufence(struct ufence_bind *binds, int count)
{
	for (int i = 0; i < count; i++)
		free(binds[i].fence_data);

	free(binds);
}

static void basic_ufence_client(struct xe_eudebug_client *c)
{
	const unsigned int n = UFENCE_EVENT_COUNT_EXPECTED;
	struct xe_eudebug_private_data *data = c->data;
	uint32_t vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
	size_t bo_size = n * xe_get_default_alignment(c->fd);
	uint32_t bo = xe_bo_create(c->fd, 0, bo_size,
				   system_memory(c->fd), 0);

	struct ufence_bind *binds = create_binds_with_ufence(c->fd, n);

	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		xe_eudebug_client_vm_bind_map_with_debug_data(c, vm, b->addr, b->range, bo, 0, NULL,
							      PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
							      0, &b->f, 1);
	}

	if (data->flags & VM_BIND_UFENCE_NO_ACK)
		client_wait_ufences_no_ack(c, vm, binds, n);
	else
		client_wait_ufences_timeout(c, binds, n);

	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		xe_eudebug_client_vm_bind_unmap_with_debug_data(c, vm, b->addr, b->range);
	}

	destroy_binds_with_ufence(binds, n);
	gem_close(c->fd, bo);
	xe_eudebug_client_vm_destroy(c, vm);
}

#define DEBUG_DATA_COUNT 4
/* The op event is as long as the path it carries, so keep room for one */
#define DEBUG_DATA_EVENT_MAX \
	(sizeof(struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data) + PATH_MAX)
struct ufence_priv {
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence ufence_events[UFENCE_EVENT_COUNT_MAX];
	union {
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data ev;
		uint8_t raw[DEBUG_DATA_EVENT_MAX];
	} debug_data_events[DEBUG_DATA_COUNT];
	uint64_t ufence_event_seqno[UFENCE_EVENT_COUNT_MAX];
	uint64_t ufence_event_vm_addr_start[UFENCE_EVENT_COUNT_MAX];
	uint64_t ufence_event_vm_addr_range[UFENCE_EVENT_COUNT_MAX];
	unsigned int ufence_event_count;
	unsigned int vm_bind_op_count;
	pthread_mutex_t mutex;
};

static struct ufence_priv *ufence_priv_create(void)
{
	pthread_mutexattr_t attr;
	struct ufence_priv *priv;

	priv = mmap(0, ALIGN(sizeof(*priv), PAGE_SIZE),
		    PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	igt_assert(priv != MAP_FAILED);
	memset(priv, 0, sizeof(*priv));

	pthread_mutexattr_init(&attr);
	pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
	pthread_mutex_init(&priv->mutex, &attr);
	pthread_mutexattr_destroy(&attr);

	return priv;
}

static void ufence_priv_destroy(struct ufence_priv *priv)
{
	pthread_mutex_destroy(&priv->mutex);
	munmap(priv, ALIGN(sizeof(*priv), PAGE_SIZE));
}

static void ack_fences(struct xe_eudebug_debugger *d)
{
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;

	for (int i = 0; i < priv->ufence_event_count; i++)
		xe_eudebug_ack_ufence(d->fd, &priv->ufence_events[i]);
}

static void basic_ufence_trigger(struct xe_eudebug_debugger *d,
				 struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence *ef = (void *)e;
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;

		xe_eudebug_event_to_str(e, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_debug("ufence event received: %s\n", event_str);

		xe_eudebug_assert_f(d, priv->ufence_event_count < UFENCE_EVENT_COUNT_EXPECTED,
				    "surplus ufence event received: %s\n", event_str);
		xe_eudebug_assert(d, ef->vm_bind_ref_seqno);

		memcpy(&priv->ufence_events[priv->ufence_event_count++], ef, sizeof(*ef));

		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, ef->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb, "vm bind event with seqno (%lld) not found\n",
				    ef->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE,
				    "vm bind event does not have ufence: %s\n", event_str);
	}
}

static int wait_for_ufence_events(struct ufence_priv *priv, int timeout_ms)
{
	int ret = -ETIMEDOUT;

	igt_for_milliseconds(timeout_ms) {
		pthread_mutex_lock(&priv->mutex);
		if (priv->ufence_event_count == UFENCE_EVENT_COUNT_EXPECTED)
			ret = 0;
		pthread_mutex_unlock(&priv->mutex);

		if (!ret)
			break;
		usleep(1000);
	}

	return ret;
}

static void ufence_no_ack_session_work(struct xe_eudebug_session *s)
{
	struct xe_eudebug_private_data *data = s->priv;
	struct ufence_priv *priv = data->uf_priv;
	struct xe_eudebug_debugger *d = s->debugger;

	xe_eudebug_debugger_wait_stage(s, STAGE_NO_ACK_READY_FOR_PARTIAL_ACK);
	xe_eudebug_assert_f(d,
			    wait_for_ufence_events(priv, XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * MSEC_PER_SEC) == 0,
			    "missing ufence events\n");

	for (int i = 0; i < UFENCE_EVENT_COUNT_EXPECTED - NO_ACK_HELD_COUNT; i++)
		xe_eudebug_ack_ufence(d->fd, &priv->ufence_events[i]);
	xe_eudebug_debugger_signal_stage(d, STAGE_NO_ACK_PARTIAL_ACK_DONE);

	xe_eudebug_debugger_wait_stage(s, STAGE_CLIENT_WAIT_ON_UFENCE_DONE);

	for (int i = UFENCE_EVENT_COUNT_EXPECTED - NO_ACK_HELD_COUNT;
	     i < UFENCE_EVENT_COUNT_EXPECTED; i++)
		xe_eudebug_ack_ufence(d->fd, &priv->ufence_events[i]);
	xe_eudebug_debugger_signal_stage(d, STAGE_NO_ACK_FINAL_ACK_DONE);
}

static void ufence_session_work(struct xe_eudebug_session *s)
{
	struct xe_eudebug_private_data *data = s->priv;
	struct ufence_priv *priv = data->uf_priv;
	struct xe_eudebug_debugger *d = s->debugger;
	struct xe_eudebug_client *c = s->client;

	if (data->flags & VM_BIND_UFENCE_NO_ACK) {
		ufence_no_ack_session_work(s);
		return;
	}

	xe_eudebug_debugger_wait_stage(s, STAGE_CLIENT_WAIT_ON_UFENCE_DONE);
	xe_eudebug_assert_f(d,
			    wait_for_ufence_events(priv, XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * MSEC_PER_SEC) == 0,
			    "missing ufence events\n");

	if (data->flags & VM_BIND_DELAY_UFENCE_ACK)
		sleep(XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * 4 / 5);

	if (data->flags & VM_BIND_UFENCE_SIGINT_CLIENT) {
		kill(c->pid, SIGINT);
		c->pid = 0;
		c->done = 1;
	} else if (data->flags & VM_BIND_UFENCE_DISCONNECT) {
		close(d->fd);
	} else {
		ack_fences(d);
	}
}

/**
 * SUBTEST: basic-vm-bind-ufence
 * Functionality: VM bind event
 * Description:
 *      Give user fence in application and check if ufence ack works
 *
 * SUBTEST: basic-vm-bind-ufence-delay-ack
 * Functionality: VM bind event
 * Description:
 *	Give user fence in application and check if delayed ufence ack works
 *
 * SUBTEST: basic-vm-bind-ufence-disconnect
 * Functionality: VM bind event
 * Description:
 *	Give user fence in application, hold it, drop the debugger connection and check if anything
 *	breaks. Expect that held acks are released when connection is dropped.
 *
 * SUBTEST: basic-vm-bind-ufence-sigint-client
 * Functionality: SIGINT
 * Description:
 *	Give user fence in application, hold it, send SIGINT to client and check if anything breaks.
 *
 * SUBTEST: basic-vm-bind-ufence-no-ack
 * Functionality: VM bind event
 * Description:
 *	Verify that missing debugger ACK for VM_BIND ufence blocks the application.
 *	ACKs only the first (N-2) ufences immediately, verifies last 2 are blocked,
 *	then delivers remaining ACKs and confirms client unblocks.
 */
static void test_basic_ufence(int fd, uint64_t flags)
{
	struct xe_eudebug_debugger *d;
	struct xe_eudebug_private_data *data;
	struct xe_eudebug_session *s;
	struct ufence_priv *priv;
	uint32_t filter = XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE;

	priv = ufence_priv_create();
	data = xe_eudebug_private_data_create(flags);
	data->uf_priv = priv;
	s = xe_eudebug_session_create(fd, basic_ufence_client,
				      ufence_session_work, data);
	d = s->debugger;

	xe_eudebug_debugger_add_trigger(d,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
					basic_ufence_trigger);

	xe_eudebug_session_run(s);

	if (flags & VM_BIND_UFENCE_SIGINT_CLIENT ||
	    flags & VM_BIND_UFENCE_DISCONNECT)
		filter = XE_EUDEBUG_FILTER_ALL;

	xe_eudebug_session_check(s, true, filter);

	xe_eudebug_session_destroy(s);
	ufence_priv_destroy(priv);
	xe_eudebug_private_data_destroy(data);
}

struct vm_bind_clear_thread_priv {
	struct drm_xe_engine_class_instance *hwe;
	struct xe_eudebug_client *c;
	pthread_t thread;
	uint64_t region;
	unsigned long sum;
};

struct vm_bind_clear_priv {
	unsigned long unbind_count;
	unsigned long bind_count;
	unsigned long sum;
	bool faultable;
};

static struct vm_bind_clear_priv *vm_bind_clear_priv_create(void)
{
	struct vm_bind_clear_priv *priv;

	priv = mmap(0, ALIGN(sizeof(*priv), PAGE_SIZE),
		    PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	igt_assert(priv != MAP_FAILED);
	memset(priv, 0, sizeof(*priv));

	return priv;
}

static void vm_bind_clear_priv_destroy(struct vm_bind_clear_priv *priv)
{
	munmap(priv, ALIGN(sizeof(*priv), PAGE_SIZE));
}

static void *vm_bind_clear_thread(void *data)
{
	const uint32_t CS_GPR0 = 0x600;
	const size_t batch_size = 16;
	struct drm_xe_sync uf_sync = {
		.type = DRM_XE_SYNC_TYPE_USER_FENCE, .flags = DRM_XE_SYNC_FLAG_SIGNAL,
	};
	struct vm_bind_clear_thread_priv *priv = data;
	struct xe_eudebug_client *c = priv->c;
	struct xe_eudebug_private_data *pdata = c->data;
	uint32_t gtt_size = 1ull << min_t(uint32_t, xe_va_bits(c->fd), 48);
	uint32_t vm_flags = XE_EUDEBUG_VM_FLAGS;
	size_t bo_size = xe_bb_size(c->fd, batch_size);
	unsigned long count = 0;
	uint64_t *fence_data;
	uint32_t vm;

	vm_flags |= (pdata->flags & TEST_FAULTABLE) ? DRM_XE_VM_CREATE_FLAG_FAULT_MODE : 0;
	vm = xe_eudebug_client_vm_create(c, vm_flags, 0);

	/* init uf_sync */
	fence_data = aligned_alloc(xe_get_default_alignment(c->fd), sizeof(*fence_data));
	igt_assert(fence_data);
	uf_sync.timeline_value = 1337;

	igt_debug("Run on: %s%u\n", xe_engine_class_string(priv->hwe->engine_class),
		  priv->hwe->engine_instance);

	igt_until_timeout(5) {
		struct drm_xe_ext_set_property eq_ext = {
			.base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY,
			.property = PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG,
			.value = PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE,
		};
		struct drm_xe_exec_queue_create eq_create = { 0 };
		uint32_t clean_bo = 0;
		uint32_t batch_bo = 0;
		uint64_t clean_offset, batch_offset;
		uint32_t exec_queue;
		uint32_t *map, *cs;
		uint64_t delta;

		/* Fast hardware can fill the event logs before the timeout */
		if (xe_eudebug_event_log_fill_percent(c->log) > 70) {
			igt_debug("Event log %u%% full, stopping after %lu rounds\n",
				  xe_eudebug_event_log_fill_percent(c->log), count);
			break;
		}

		/* calculate offsets (vma addresses) */
		batch_offset = (random() * SZ_2M) & (gtt_size - 1);
		/* XXX: for some platforms/memory regions batch offset '0' can be problematic */
		if (batch_offset == 0)
			batch_offset = SZ_2M;

		do {
			clean_offset = (random() * SZ_2M) & (gtt_size - 1);
			if (clean_offset == 0)
				clean_offset = SZ_2M;
		} while (clean_offset == batch_offset);

		batch_offset += random() % SZ_2M & -bo_size;
		clean_offset += random() % SZ_2M & -bo_size;

		delta = (random() % bo_size) & -4;

		uf_sync.addr = to_user_pointer(fence_data);
		/* prepare clean bo */
		clean_bo = xe_bo_create(c->fd, vm, bo_size, priv->region,
					DRM_XE_GEM_CREATE_FLAG_NEEDS_VISIBLE_VRAM);
		memset(fence_data, 0, sizeof(*fence_data));
		xe_eudebug_client_vm_bind_map_with_debug_data(c, vm, clean_offset, bo_size,
							      clean_bo, 0, NULL,
							      PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
							      0, &uf_sync, 1);
		xe_wait_ufence(c->fd, fence_data, uf_sync.timeline_value, 0,
			       XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC);

		/* prepare batch bo */
		batch_bo = xe_bo_create(c->fd, vm, bo_size, priv->region,
					DRM_XE_GEM_CREATE_FLAG_NEEDS_VISIBLE_VRAM);
		memset(fence_data, 0, sizeof(*fence_data));
		xe_eudebug_client_vm_bind_map_with_debug_data(c, vm, batch_offset, bo_size,
							      batch_bo, 0, NULL,
							      PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
							      0, &uf_sync, 1);
		xe_wait_ufence(c->fd, fence_data, uf_sync.timeline_value, 0,
			       XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC);

		map = xe_bo_map(c->fd, batch_bo, bo_size);

		cs = map;
		*cs++ = MI_NOOP | 0xc5a3;
		*cs++ = MI_LOAD_REGISTER_MEM_CMD | MI_LRI_LRM_CS_MMIO | 2;
		*cs++ = CS_GPR0;
		*cs++ = clean_offset + delta;
		*cs++ = (clean_offset + delta) >> 32;
		*cs++ = MI_STORE_REGISTER_MEM_CMD | MI_LRI_LRM_CS_MMIO | 2;
		*cs++ = CS_GPR0;
		*cs++ = batch_offset;
		*cs++ = batch_offset >> 32;
		*cs++ = MI_BATCH_BUFFER_END;

		/* execute batch */
		eq_create.width = 1;
		eq_create.num_placements = 1;
		eq_create.vm_id = vm;
		eq_create.instances = to_user_pointer(priv->hwe);
		eq_create.extensions = to_user_pointer(&eq_ext);
		exec_queue = xe_eudebug_client_exec_queue_create(c, &eq_create);

		uf_sync.addr = (cs - map) * 4 + batch_offset;
		xe_exec_sync(c->fd, exec_queue, batch_offset, &uf_sync, 1);
		xe_wait_ufence(c->fd, (uint64_t *)cs, uf_sync.timeline_value, exec_queue,
			       XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC);

		igt_assert_eq(*map, 0);

		/* cleanup */
		xe_eudebug_client_exec_queue_destroy(c, &eq_create);
		munmap(map, bo_size);

		xe_eudebug_client_vm_bind_unmap_with_debug_data(c, vm, batch_offset, bo_size);
		gem_close(c->fd, batch_bo);

		xe_eudebug_client_vm_bind_unmap_with_debug_data(c, vm, clean_offset, bo_size);
		gem_close(c->fd, clean_bo);

		count++;
	}

	priv->sum = count;

	free(fence_data);

	return NULL;
}

static void vm_bind_clear_client(struct xe_eudebug_client *c)
{
	struct xe_device *xe_dev = xe_device_get(c->fd);
	int count = xe_number_engines(c->fd) * xe_dev->mem_regions->num_mem_regions;
	uint64_t memreg = all_memory_regions(c->fd);
	struct xe_eudebug_private_data *data = c->data;
	struct vm_bind_clear_priv *priv = data->vm_bind_priv;
	int current = 0, started;
	struct drm_xe_engine_class_instance *engine;
	struct vm_bind_clear_thread_priv *threads;
	uint64_t region;

	threads = calloc(count, sizeof(*threads));
	igt_assert(threads);
	priv->sum = 0;

	/*
	 * count has room for every engine, but threads only run on the
	 * engines that can be debugged, so join only the ones started.
	 */
	xe_for_each_mem_region(fd, memreg, region) {
		xe_eudebug_for_each_engine(c->fd, engine) {
			igt_assert(current < count);
			threads[current].c = c;
			threads[current].hwe = engine;
			threads[current].region = region;

			igt_assert_eq(pthread_create(&threads[current].thread, NULL,
						     vm_bind_clear_thread,
						     &threads[current]), 0);
			current++;
		}
	}
	started = current;

	for (current = 0; current < started; current++)
		pthread_join(threads[current].thread, NULL);

	xe_for_each_mem_region(fd, memreg, region) {
		unsigned long sum = 0;

		for (current = 0; current < started; current++)
			if (threads[current].region == region)
				sum += threads[current].sum;

		igt_info("%s sampled %lu objects\n", xe_region_name(region), sum);
		priv->sum += sum;
	}

	free(threads);
	xe_device_put(c->fd);
}

static void vm_bind_clear_test_trigger(struct xe_eudebug_debugger *d,
				       struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;
	struct xe_eudebug_private_data *data = d->data;
	struct vm_bind_clear_priv *priv = data->vm_bind_priv;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		igt_debug("vm bind op event received with ref %lld, addr 0x%llx, range 0x%llx\n",
			  eo->vm_bind_ref_seqno, eo->addr, eo->range);

		/*
		 * In faultable VM mode, VRAM pages are zeroed on-demand
		 * by the GPU fault handler on first GPU access. A CPU
		 * pread via VM_OPEN before the GPU has faulted the page
		 * reads dirty/uninitialized VRAM content. Skip the
		 * memory check here; the thread's igt_assert_eq(*map, 0)
		 * validates correctness after first GPU access.
		 */
		if (!priv->faultable && (random() & 1)) {
			struct prelim_drm_xe_eudebug_vm_open vo = { 0, };
			struct prelim_drm_xe_eudebug_event_vm_bind *eb;
			uint32_t v = 0xc1c1c1c1;
			int fd, delta, r;

			eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
				xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);
			igt_assert(eb);

			vo.vm_handle = eb->vm_handle;

			fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
			igt_assert_lte(0, fd);

			delta = (random() % eo->range) & -4;
			r = pread(fd, &v, sizeof(v), eo->addr + delta);
			igt_assert_eq(r, sizeof(v));
			igt_assert_eq_u32(v, 0);

			close(fd);
		}
		priv->bind_count++;
	}

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY)
		priv->unbind_count++;
}

static void vm_bind_clear_ack_trigger(struct xe_eudebug_debugger *d,
				      struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence *ef = (void *)e;

	xe_eudebug_ack_ufence(d->fd, ef);
}

/**
 * SUBTEST: vm-bind-clear
 * Functionality: memory access
 * Description:
 *      Check that fresh buffers we vm_bind into the ppGTT are always clear.
 *
 * SUBTEST: vm-bind-clear-faultable
 * Functionality: memory access with FAULTABLE_VM
 * Description:
 *      Fault variation of test vm-bind-clear.
 */
static void test_vm_bind_clear(int fd, uint64_t flags)
{
	struct xe_eudebug_private_data *data;
	struct vm_bind_clear_priv *priv;
	struct xe_eudebug_session *s;

	igt_require(!(flags & TEST_FAULTABLE) || !xe_supports_faults(fd));

	priv = vm_bind_clear_priv_create();
	priv->faultable = !!(flags & TEST_FAULTABLE);
	data = xe_eudebug_private_data_create(flags);
	data->vm_bind_priv = priv;
	s = xe_eudebug_session_create(fd, vm_bind_clear_client, NULL, data);

	xe_eudebug_debugger_add_trigger(s->debugger,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					vm_bind_clear_test_trigger);
	xe_eudebug_debugger_add_trigger(s->debugger, PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
					vm_bind_clear_ack_trigger);

	/* Not xe_eudebug_session_run(), printing the near full logs takes long */
	xe_eudebug_session_start(s);
	xe_eudebug_session_finish(s);

	igt_assert_eq(priv->bind_count, priv->unbind_count);
	igt_assert_eq(priv->sum * 2, priv->bind_count);

	xe_eudebug_session_destroy(s);
	vm_bind_clear_priv_destroy(priv);
	xe_eudebug_private_data_destroy(data);
}

#define UFENCE_CLIENT_VM_TEST_VAL_START 0xaaaaaaaa
#define UFENCE_CLIENT_VM_TEST_VAL_END 0xbbbbbbbb

static void client_wait_ufences(struct xe_eudebug_client *c, int num_ufences,
				struct ufence_bind *binds)
{
	for (int i = 0; i < num_ufences; i++) {
		int err;
		int64_t timeout_ns;
		struct ufence_bind *b = &binds[i];

		timeout_ns = XE_EUDEBUG_DEFAULT_TIMEOUT_SEC * NSEC_PER_SEC;
		err = __xe_wait_ufence(c->fd,
				       &b->fence_data->vm_sync, b->f.timeline_value,
				       0, &timeout_ns);
		igt_assert_eq(err, 0);
		igt_assert_eq(b->fence_data->vm_sync, b->f.timeline_value);
		igt_debug("wait #%d completed\n", i);
	}
}

static void vma_ufence_client(struct xe_eudebug_client *c)
{
	const unsigned int n = UFENCE_EVENT_COUNT_EXPECTED;
	struct xe_eudebug_private_data *data = c->data;
	struct ufence_bind *binds = create_binds_with_ufence(c->fd, n);
	uint32_t vm_flags = XE_EUDEBUG_VM_FLAGS;
	size_t bo_size = xe_get_default_alignment(c->fd);
	uint64_t items = bo_size / sizeof(uint32_t);
	uint32_t bo[UFENCE_EVENT_COUNT_EXPECTED];
	uint32_t *ptr[UFENCE_EVENT_COUNT_EXPECTED];
	uint32_t vm;

	vm_flags |= (data->flags & TEST_FAULTABLE) ? DRM_XE_VM_CREATE_FLAG_FAULT_MODE : 0;
	vm = xe_eudebug_client_vm_create(c, vm_flags, 0);

	for (int i = 0; i < n; i++) {
		bo[i] = xe_bo_create(c->fd, 0, bo_size,
				     system_memory(c->fd), 0);
		ptr[i] = xe_bo_map(c->fd, bo[i], bo_size);
		igt_assert(ptr[i]);
		memset(ptr[i], UFENCE_CLIENT_VM_TEST_VAL_START, bo_size);
	}

	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		xe_eudebug_client_vm_bind_map_with_debug_data(c, vm, b->addr, b->range, bo[i], 0, NULL,
							      PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
							      0, &b->f, 1);
	}

	client_wait_ufences(c, n, binds);

	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		for (int j = 0; j < items; j++)
			igt_assert_eq(ptr[i][j], UFENCE_CLIENT_VM_TEST_VAL_END);

		xe_eudebug_client_vm_bind_unmap_with_debug_data(c, vm, b->addr, b->range);
	}

	destroy_binds_with_ufence(binds, n);

	for (int i = 0; i < n; i++) {
		munmap(ptr[i], bo_size);
		gem_close(c->fd, bo[i]);
	}

	xe_eudebug_client_vm_destroy(c, vm);
}

static void debugger_test_vma_ufence(struct xe_eudebug_debugger *d,
				     uint64_t vm_handle,
				     uint64_t va_start,
				     uint64_t va_length)
{
	struct prelim_drm_xe_eudebug_vm_open vo = { 0, };
	uint32_t *v1, *v2;
	uint32_t items = va_length / sizeof(uint32_t);
	int fd;
	int r, i;

	v1 = malloc(va_length);
	igt_assert(v1);
	v2 = malloc(va_length);
	igt_assert(v2);

	vo.vm_handle = vm_handle;

	fd = igt_ioctl(d->fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, &vo);
	igt_assert_lte(0, fd);

	r = pread(fd, v1, va_length, va_start);
	igt_assert_eq(r, va_length);

	for (i = 0; i < items; i++)
		igt_assert_eq(v1[i], UFENCE_CLIENT_VM_TEST_VAL_START);

	memset(v1, UFENCE_CLIENT_VM_TEST_VAL_END, va_length);

	r = pwrite(fd, v1, va_length, va_start);
	igt_assert_eq(r, va_length);

	lseek(fd, va_start, SEEK_SET);
	r = read(fd, v2, va_length);
	igt_assert_eq(r, va_length);

	for (i = 0; i < items; i++)
		igt_assert_eq_u64(v1[i], v2[i]);

	fsync(fd);

	close(fd);
	free(v1);
	free(v2);
}

static void vma_ufence_op_trigger(struct xe_eudebug_debugger *d,
				  struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;
		unsigned int op_count = priv->vm_bind_op_count++;

		xe_eudebug_event_to_str(e, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_debug("vm bind op event: ref %lld, addr 0x%llx, range 0x%llx, op_count %u\n",
			  eo->vm_bind_ref_seqno,
			  eo->addr,
			  eo->range,
			  op_count);
		igt_debug("vm bind op event received: %s\n", event_str);
		xe_eudebug_assert(d, eo->vm_bind_ref_seqno);
		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);

		xe_eudebug_assert_f(d, eb, "vm bind event with seqno (%lld) not found\n",
				    eo->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE,
				    "vm bind event does not have ufence: %s\n", event_str);

		priv->ufence_event_seqno[op_count] = eo->vm_bind_ref_seqno;
		priv->ufence_event_vm_addr_start[op_count] = eo->addr;
		priv->ufence_event_vm_addr_range[op_count] = eo->range;
	}
}

static void vma_ufence_trigger(struct xe_eudebug_debugger *d,
			       struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence *ef = (void *)e;
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;
	unsigned int ufence_count = priv->ufence_event_count;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;
		uint64_t addr = priv->ufence_event_vm_addr_start[ufence_count];
		uint64_t range = priv->ufence_event_vm_addr_range[ufence_count];

		xe_eudebug_event_to_str(e, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_debug("ufence event received: %s\n", event_str);

		xe_eudebug_assert_f(d, priv->ufence_event_count < UFENCE_EVENT_COUNT_EXPECTED,
				    "surplus ufence event received: %s\n", event_str);
		xe_eudebug_assert(d, ef->vm_bind_ref_seqno);

		memcpy(&priv->ufence_events[priv->ufence_event_count++], ef, sizeof(*ef));

		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, ef->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb, "vm bind event with seqno (%lld) not found\n",
				    ef->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE,
				    "vm bind event does not have ufence: %s\n", event_str);
		igt_debug("vm bind ufence event received with ref %lld, addr 0x%" PRIu64 ", range 0x%" PRIu64 "\n",
			  ef->vm_bind_ref_seqno,
			  addr,
			  range);
		debugger_test_vma_ufence(d, eb->vm_handle,
					 addr, range);

		xe_eudebug_ack_ufence(d->fd, ef);
	}
}

/**
 * SUBTEST: vma-ufence
 * Functionality: check ufence blocking
 * Description:
 *      Intercept vm bind after receiving ufence event, then access target vm and write to it.
 *      Then check on client side if the write was successful.
 *
 * SUBTEST: vma-ufence-faultable
 * Functionality: check ufence blocking with FAULTABLE_VM
 * Description:
 *      Fault variation of test vma-ufence.
 */
static void test_vma_ufence(int fd, uint64_t flags)
{
	struct xe_eudebug_session *s;
	struct xe_eudebug_private_data *data;
	struct ufence_priv *priv;

	igt_require(!(flags & TEST_FAULTABLE) || !xe_supports_faults(fd));

	priv = ufence_priv_create();
	data = xe_eudebug_private_data_create(flags);
	data->uf_priv = priv;
	s = xe_eudebug_session_create(fd, vma_ufence_client, NULL, data);

	xe_eudebug_debugger_add_trigger(s->debugger,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					vma_ufence_op_trigger);
	xe_eudebug_debugger_add_trigger(s->debugger,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
					vma_ufence_trigger);

	xe_eudebug_session_run(s);
	xe_eudebug_session_check(s, true, XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE);

	xe_eudebug_session_destroy(s);
	ufence_priv_destroy(priv);
	xe_eudebug_private_data_destroy(data);
}

#define DEBUG_DATA_FPATH_TEMPLATE "/tmp/xe_eudebug_debug_data-%d"
#define DEBUG_DATA_SIZE 16 * PATH_MAX

static void debug_data_init(struct ufence_bind *b, int idx)
{
	const uint32_t debug_data_size = DEBUG_DATA_SIZE;
	uint8_t *debug_data_content;
	size_t written;
	FILE *file;

	b->pseudopath = idx;

	if (idx)
		return;

	snprintf(b->pathname, PATH_MAX, DEBUG_DATA_FPATH_TEMPLATE, rand());
	igt_debug("Debug data file path: %s\n", b->pathname);

	debug_data_content = calloc(debug_data_size, sizeof(*debug_data_content));
	igt_assert(debug_data_content);

	for (int i = 0; i < debug_data_size; i++)
		debug_data_content[i] = i % 256;

	file = fopen(b->pathname, "wb");
	igt_assert(file);

	written = fwrite(debug_data_content, 1, debug_data_size, file);
	igt_assert(written == debug_data_size);

	fsync(fileno(file));
	fclose(file);

	free(debug_data_content);
}

static void debug_data_fini(struct ufence_bind *b, int idx)
{
	if (idx)
		return;

	igt_assert(b->pathname);
	remove(b->pathname);
}

static void debug_data_ufence_client(struct xe_eudebug_client *c)
{
	const unsigned int n = DEBUG_DATA_COUNT;
	struct ufence_bind *binds = create_binds_with_ufence(c->fd, n);
	uint32_t vm;

	size_t bo_size = xe_get_default_alignment(c->fd);
	uint32_t bo[n];
	uint32_t *ptr[n];

	vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);

	for (int i = 0; i < n; i++)
		debug_data_init(&binds[i], i);

	for (int i = 0; i < n; i++) {
		bo[i] = xe_bo_create(c->fd, 0, bo_size,
				     system_memory(c->fd), 0);
		ptr[i] = xe_bo_map(c->fd, bo[i], bo_size);
		igt_assert(ptr[i]);
		memset(ptr[i], UFENCE_CLIENT_VM_TEST_VAL_START, bo_size);
	}

	/*
	 * Wait for each bind before submitting the next one. The client logs
	 * its ufence event when it submits the bind, while the kernel only
	 * emits it once the bind is processed, so with several binds in flight
	 * the ufence events of two of them can be delivered back to back after
	 * the debug data events of both, and the log comparison fails.
	 */
	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		xe_eudebug_client_vm_bind_debug_data_add(c, vm, 0, b->addr, b->range, b->pseudopath,
							 b->pseudopath ? NULL : b->pathname,
							 &b->f, 1);
		client_wait_ufences(c, 1, b);
	}

	for (int i = 0; i < n; i++) {
		struct ufence_bind *b = &binds[i];

		xe_eudebug_client_vm_bind_debug_data_remove(c, vm, b->addr, b->range);
		debug_data_fini(b, i);
	}

	destroy_binds_with_ufence(binds, n);
	xe_eudebug_client_vm_destroy(c, vm);
}

static int debug_data_event_idx(struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *event)
{
	if (!(event->flags & PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO))
		return 0;
	else if (event->pseudopath == PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA)
		return 1;
	else if (event->pseudopath == PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA)
		return 2;
	else
		return 3;
}

static void debug_data_op_trigger(struct xe_eudebug_debugger *d,
				  struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = (void *)e;
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];
		struct prelim_drm_xe_eudebug_event_vm_bind *eb;
		unsigned int op_count = priv->vm_bind_op_count++;
		int idx = debug_data_event_idx(eo);

		xe_eudebug_event_to_str(e, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_debug("vm bind op event: ref %lld, addr 0x%llx, range 0x%llx, op_count %u\n",
			  eo->vm_bind_ref_seqno,
			  eo->addr,
			  eo->range,
			  op_count);
		igt_debug("vm bind op event received: %s\n", event_str);
		xe_eudebug_assert(d, eo->vm_bind_ref_seqno);
		eb = (struct prelim_drm_xe_eudebug_event_vm_bind *)
			xe_eudebug_event_log_find_seqno(d->log, eo->vm_bind_ref_seqno);

		xe_eudebug_assert_f(d, eb, "vm bind event with seqno (%lld) not found\n",
				    eo->vm_bind_ref_seqno);
		xe_eudebug_assert_f(d, eb->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE,
				    "vm bind event does not have ufence: %s\n", event_str);

		xe_eudebug_assert_f(d, e->len <= DEBUG_DATA_EVENT_MAX,
				    "op event of %u bytes does not fit: %s\n",
				    e->len, event_str);
		memcpy(&priv->debug_data_events[idx].ev, eo, e->len);
	}
}

static void check_debug_data(struct xe_eudebug_debugger *d,
			     struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo)
{
	uint8_t *debug_data_content;
	size_t read;
	FILE *file;
	int i;

	igt_assert_eq(eo->range, BINDS_WITH_UFENCE_RANGE);
	igt_assert_eq(eo->addr, BINDS_WITH_UFENCE_BASE_ADDR + debug_data_event_idx(eo) * eo->range);
	igt_assert_eq(eo->reserved, 0);

	if (eo->flags & PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO) {
		igt_assert_eq(eo->offset, 0);
		return;
	}

	file = fopen(eo->pathname, "rb");
	igt_assert(file);

	debug_data_content = malloc(DEBUG_DATA_SIZE);
	read = fread(debug_data_content, 1, DEBUG_DATA_SIZE, file);
	igt_assert_eq(read, DEBUG_DATA_SIZE);

	for (i = 0; i < read; i++)
		igt_assert_eq(debug_data_content[i], i % 256);

	free(debug_data_content);
	fclose(file);
}

static void debug_data_ufence_trigger(struct xe_eudebug_debugger *d,
				      struct prelim_drm_xe_eudebug_event *e)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence *ef = (void *)e;
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo;
	struct xe_eudebug_private_data *data = d->data;
	struct ufence_priv *priv = data->uf_priv;

	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];
		bool found = false;

		xe_eudebug_event_to_str(e, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_debug("ufence event received: %s\n", event_str);

		xe_eudebug_assert_f(d, priv->ufence_event_count < DEBUG_DATA_COUNT,
				    "surplus ufence event received: %s\n", event_str);
		xe_eudebug_assert(d, ef->vm_bind_ref_seqno);

		for (int i = 0; i < DEBUG_DATA_COUNT; ++i) {
			if (priv->debug_data_events[i].ev.vm_bind_ref_seqno == ef->vm_bind_ref_seqno) {
				eo = &priv->debug_data_events[i].ev;
				found = true;
				break;
			}
		}

		xe_eudebug_assert_f(d, found,
				    "vm bind op event with ref seqno (%lld) not found\n",
				    ef->vm_bind_ref_seqno);

		check_debug_data(d, eo);

		xe_eudebug_ack_ufence(d->fd, ef);
	}
}

/**
 * SUBTEST: vm-bind-debug-data-ufence
 * Functionality: VM bind debug data
 * Description:
 *	Intercept vm bind after receiving ufence event, then access debug data and ensure it matches
 *	what the address and ranges provided by the client. For file based debug data, also ensure
 *	the content matches what was written to the file by the client.
 */
static void test_debug_data(int fd)
{
	struct xe_eudebug_session *s;
	struct xe_eudebug_private_data *data;
	struct ufence_priv *priv;

	priv = ufence_priv_create();
	data = xe_eudebug_private_data_create(0);
	data->uf_priv = priv;

	s = xe_eudebug_session_create(fd, debug_data_ufence_client, NULL, data);

	xe_eudebug_debugger_add_trigger(s->debugger,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
					debug_data_op_trigger);
	xe_eudebug_debugger_add_trigger(s->debugger,
					PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
					debug_data_ufence_trigger);

	xe_eudebug_session_run(s);
	xe_eudebug_session_check(s, true, 0);
	xe_eudebug_session_destroy(s);

	ufence_priv_destroy(priv);
	xe_eudebug_private_data_destroy(data);
}

/**
 * SUBTEST: vm-destroy-before-exec-queue
 * Functionality: exec queues events
 * Description:
 *	A fault mode vm can be destroyed while a debuggable exec queue on it
 *	is still alive, as the queue holds a reference. Destroy it in that
 *	order and check the session survives: the queue's destroy event
 *	carries vm handle 0, the vm being gone, rather than dropping the
 *	connection.
 */
static void vm_destroy_before_queue_client(struct xe_eudebug_client *c)
{
	struct drm_xe_engine_class_instance *hwe = NULL;
	struct drm_xe_ext_set_property eq_ext = {
		.base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY,
		.property = PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG,
		.value = PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE,
	};
	struct drm_xe_exec_queue_create create = {
		.width = 1,
		.num_placements = 1,
		.extensions = to_user_pointer(&eq_ext),
	};
	struct drm_xe_engine_class_instance *engine;

	xe_for_each_engine(c->fd, engine)
		if (engine->engine_class == DRM_XE_ENGINE_CLASS_COMPUTE ||
		    engine->engine_class == DRM_XE_ENGINE_CLASS_RENDER) {
			hwe = engine;
			break;
		}

	igt_assert(hwe);

	create.vm_id = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);
	create.instances = to_user_pointer(hwe);
	xe_eudebug_client_exec_queue_create(c, &create);

	/* The queue outlives its vm here, which only a fault mode vm allows */
	xe_eudebug_client_vm_destroy(c, create.vm_id);
	xe_eudebug_client_exec_queue_destroy(c, &create);
}

static void test_vm_destroy_before_queue(int fd)
{
	struct xe_eudebug_session *s;

	igt_require_f(!xe_supports_faults(fd), "fault mode vm is not supported\n");

	s = xe_eudebug_session_create(fd, vm_destroy_before_queue_client, NULL, NULL);
	xe_eudebug_session_run(s);
	xe_eudebug_session_check(s, true, 0);
	xe_eudebug_session_destroy(s);
}

/**
 * SUBTEST: debug-data-ufence-in-syncobj
 * Functionality: VM bind debug data
 * Description:
 *	A bind of debug data only has no page table work, so its fences are
 *	signalled by the ioctl itself, and an in syncobj makes that fail after
 *	the debugger has already been told about the bind. Check the ioctl
 *	fails and the session survives, the ufence never being signalled and
 *	so never acked.
 */
static void debug_data_in_syncobj_client(struct xe_eudebug_client *c)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = {
		.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA,
		.flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO,
		.pseudopath = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA,
		.addr = 0x100000,
		.range = 0x1000,
	};
	struct drm_xe_sync syncs[2] = {
		{
			.type = DRM_XE_SYNC_TYPE_USER_FENCE,
			.flags = DRM_XE_SYNC_FLAG_SIGNAL,
			.timeline_value = 1,
		},
		{
			/* An in fence: not SIGNAL, so the bind has to reject it */
			.type = DRM_XE_SYNC_TYPE_SYNCOBJ,
		},
	};
	uint64_t *fence_data;
	uint32_t vm;
	int ret;

	fence_data = aligned_alloc(xe_get_default_alignment(c->fd), sizeof(*fence_data));
	igt_assert(fence_data);
	memset(fence_data, 0, sizeof(*fence_data));
	syncs[0].addr = to_user_pointer(fence_data);
	syncs[1].handle = syncobj_create(c->fd, DRM_SYNCOBJ_CREATE_SIGNALED);

	vm = xe_eudebug_client_vm_create(c, XE_EUDEBUG_VM_FLAGS, 0);

	ret = ___xe_vm_bind(c->fd, vm, 0, 0, 0, 0, 0,
			    PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA, 0,
			    syncs, 2, 0, 0, 0, to_user_pointer(&op_ext));
	igt_assert_eq(ret, -EOPNOTSUPP);
	igt_assert_eq_u64(*fence_data, 0);

	syncobj_destroy(c->fd, syncs[1].handle);
	free(fence_data);
	xe_eudebug_client_vm_destroy(c, vm);
}

static void test_debug_data_in_syncobj(int fd)
{
	struct xe_eudebug_session *s;

	s = xe_eudebug_session_create(fd, debug_data_in_syncobj_client, NULL, NULL);
	xe_eudebug_session_run(s);
	/*
	 * The bind is relayed before its fences are signalled, so the
	 * debugger sees a bind the client could not log as done. Only the
	 * session surviving is checked here.
	 */
	xe_eudebug_session_check(s, true, XE_EUDEBUG_FILTER_EVENT_VM_BIND |
				XE_EUDEBUG_FILTER_EVENT_VM_BIND_OP_DEBUG_DATA |
				XE_EUDEBUG_FILTER_EVENT_VM_BIND_UFENCE);
	xe_eudebug_session_destroy(s);
}

/**
 * SUBTEST: basic-exec-queues-enable
 * Functionality: exec queues events
 * Description:
 *      Test the exec queue property of enabling eudebug
 */
static void test_basic_exec_queues_enable(int fd)
{
	struct drm_xe_engine_class_instance *hwe;
	struct drm_xe_ext_set_property eq_ext = {
		.base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY,
		.property = PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG,
		.value = 0,
	};
	const uint64_t success_value = PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE;
	const uint64_t ext = to_user_pointer(&eq_ext);
	uint32_t vm_non_lr, vm_lr, vm_fault;

	vm_non_lr = xe_vm_create(fd, 0, 0);
	igt_assert_lte(0, vm_non_lr);

	vm_lr = xe_vm_create(fd, DRM_XE_VM_CREATE_FLAG_LR_MODE, 0);
	igt_assert_lte(0, vm_lr);

	vm_fault = xe_vm_create(fd, XE_EUDEBUG_VM_FLAGS, 0);
	igt_assert_lte(0, vm_fault);

	xe_for_each_engine(fd, hwe) {
		uint32_t id;
		int ret, i;

		for (i = 0; i <= 64; i++) {
			if (i == 0)
				eq_ext.value = 0;
			else
				eq_ext.value = (1 << (i - 1));

			ret = __xe_exec_queue_create(fd, vm_fault, 1, 1,
						     hwe, ext, &id);
			if (hwe->engine_class != DRM_XE_ENGINE_CLASS_COMPUTE &&
			    hwe->engine_class != DRM_XE_ENGINE_CLASS_RENDER) {
				igt_assert_eq(ret, -EINVAL);
				continue;
			}

			if (eq_ext.value == success_value) {
				igt_assert_lte(0, ret);
				xe_exec_queue_destroy(fd, id);

				/* Wrong type of vm */
				ret = __xe_exec_queue_create(fd, vm_non_lr, 1, 1,
							     hwe, ext, &id);
				igt_assert_eq(ret, -EINVAL);

				/* Long running, but not in fault mode */
				ret = __xe_exec_queue_create(fd, vm_lr, 1, 1,
							     hwe, ext, &id);
				igt_assert_eq(ret, -EINVAL);

				xe_eudebug_enable(fd, false);
				ret = __xe_exec_queue_create(fd, vm_fault, 1, 1,
							     hwe, ext, &id);
				igt_assert_eq(ret, -EPERM);
				xe_eudebug_enable(fd, true);
			} else {
				igt_assert_eq(ret, -EINVAL);
			}
		}
	}

	xe_vm_destroy(fd, vm_fault);
	xe_vm_destroy(fd, vm_lr);
	xe_vm_destroy(fd, vm_non_lr);
}

int igt_main()
{
	bool was_enabled;
	bool *multigpu_was_enabled;
	int fd, gpu_count;

	igt_fixture() {
		fd = drm_open_driver(DRIVER_XE);
		igt_require_f(!xe_supports_faults(fd), "eudebug needs fault mode vms\n");
		was_enabled = xe_eudebug_enable(fd, true);
		igt_srandom();

		igt_install_exit_handler(igt_drm_debug_mask_reset_exit_handler);
		update_debug_mask_if_ci(DRM_UT_KMS);
	}

	igt_subtest("sysfs-toggle")
		test_sysfs_toggle(fd);

	igt_subtest("basic-connect")
		test_connect(fd, 0);

	igt_subtest("basic-connect-render")
		test_connect(fd, TEST_CONNECT_RENDER);

	igt_subtest("connect-user")
		test_connect_user(fd);

	igt_subtest("basic-close")
		test_close(fd);

	igt_subtest("basic-read-event")
		test_read_event(fd);

	igt_subtest("basic-client") {
		xe_eudebug_print_version();
		test_basic_sessions(fd, CREATE_VMS, 1, true);
	}

	igt_subtest("basic-client-th")
		test_basic_sessions_th(fd, CREATE_VMS, 1, true);

	igt_subtest_group() {
		uint32_t flags[] = {0, TEST_FAULTABLE};
		const char *suffix[] = {"", "-faultable"};

		for (int i = 0; i < ARRAY_SIZE(flags); i++) {
			igt_subtest_f("basic-vm-access%s", suffix[i])
				test_vm_access(fd, flags[i], 1);

			igt_subtest_f("basic-vm-access-userptr%s", suffix[i])
				test_vm_access(fd, VM_BIND_OP_MAP_USERPTR | flags[i], 1);

			igt_subtest_f("basic-vm-access-parameters%s", suffix[i])
				test_vm_access_parameters(fd, flags[i], 1);

			igt_subtest_f("basic-vm-access-parameters-userptr%s", suffix[i])
				test_vm_access_parameters(fd, VM_BIND_OP_MAP_USERPTR | flags[i], 1);

			igt_subtest_f("vm-access-alignment%s", suffix[i])
				test_vm_access_alignment(fd, flags[i]);

			igt_subtest_f("vm-access-alignment-userptr%s", suffix[i])
				test_vm_access_alignment(fd, VM_BIND_OP_MAP_USERPTR | flags[i]);

			igt_subtest_f("vma-ufence%s", suffix[i])
				test_vma_ufence(fd, flags[i]);

			igt_subtest_f("vm-bind-clear%s", suffix[i])
				test_vm_bind_clear(fd, flags[i]);
		}
	}

	igt_subtest("multiple-sessions")
		test_basic_sessions(fd, CREATE_VMS | CREATE_EXEC_QUEUES, 4, true);

	igt_subtest("basic-exec-queues-enable")
		test_basic_exec_queues_enable(fd);

	igt_subtest("basic-exec-queues")
		test_basic_sessions(fd, CREATE_EXEC_QUEUES, 1, true);

	igt_subtest("basic-vm-bind")
		test_basic_sessions(fd, VM_BIND, 1, true);

	igt_subtest("basic-vm-bind-ufence")
		test_basic_ufence(fd, 0);

	igt_subtest("basic-vm-bind-ufence-delay-ack")
		test_basic_ufence(fd, VM_BIND_DELAY_UFENCE_ACK);

	igt_subtest("basic-vm-bind-ufence-disconnect")
		test_basic_ufence(fd, VM_BIND_UFENCE_DISCONNECT);

	igt_subtest("basic-vm-bind-ufence-sigint-client")
		test_basic_ufence(fd, VM_BIND_UFENCE_SIGINT_CLIENT);

	igt_subtest("basic-vm-bind-ufence-no-ack")
		test_basic_ufence(fd, VM_BIND_UFENCE_NO_ACK);

	igt_subtest("vm-bind-debug-data-ufence")
		test_debug_data(fd);

	igt_subtest("vm-destroy-before-exec-queue")
		test_vm_destroy_before_queue(fd);

	igt_subtest("debug-data-ufence-in-syncobj")
		test_debug_data_in_syncobj(fd);

	igt_subtest("basic-vm-bind-discovery")
		test_basic_discovery(fd, VM_BIND, true);

	igt_subtest("basic-vm-bind-vm-destroy")
		test_basic_sessions(fd, VM_BIND_VM_DESTROY, 1, false);

	igt_subtest("basic-vm-bind-vm-destroy-discovery")
		test_basic_discovery(fd, VM_BIND_VM_DESTROY, false);

	igt_subtest("discovery-race")
		test_race_discovery(fd, 0, 4);

	igt_subtest("discovery-race-sigint")
		test_race_discovery(fd, DISCOVERY_SIGINT, 1);

	igt_fixture() {
		xe_eudebug_enable(fd, was_enabled);
		drm_close_driver(fd);
	}

	igt_subtest_group() {
		igt_fixture() {
			gpu_count = drm_prepare_filtered_multigpu(DRIVER_XE);

			multigpu_was_enabled = malloc(gpu_count * sizeof(bool));
			igt_assert(multigpu_was_enabled);
			for (int i = 0; i < gpu_count; i++) {
				fd = drm_open_filtered_card(i);
				multigpu_was_enabled[i] = xe_eudebug_enable(fd, true);
				close(fd);
			}
		}

		igt_subtest("multigpu-basic-client") {
			igt_require(gpu_count >= 2);
			igt_multi_fork(child, gpu_count) {
				fd = drm_open_filtered_card(child);
				igt_assert_f(fd > 0, "cannot open gpu-%d, errno=%d\n",
					     child, errno);
				igt_assert(is_xe_device(fd));

				test_basic_sessions(fd, 0, 1, true);
				close(fd);
			}
			igt_waitchildren();
		}

		igt_subtest("multigpu-basic-client-many") {
			igt_require(gpu_count >= 2);
			igt_multi_fork(child, gpu_count) {
				fd = drm_open_filtered_card(child);
				igt_assert_f(fd > 0, "cannot open gpu-%d, errno=%d\n",
					     child, errno);
				igt_assert(is_xe_device(fd));

				test_basic_sessions(fd, 0, 4, true);
				close(fd);
			}
			igt_waitchildren();
		}

		igt_fixture() {
			for (int i = 0; i < gpu_count; i++) {
				fd = drm_open_filtered_card(i);
				xe_eudebug_enable(fd, multigpu_was_enabled[i]);
				close(fd);
			}
			free(multigpu_was_enabled);
		}
	}
}
