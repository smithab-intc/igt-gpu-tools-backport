// SPDX-License-Identifier: MIT
/*
 * Copyright © 2023 Intel Corporation
 */

#include <fcntl.h>
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "config.h"
#include "igt.h"
#include "igt_sysfs.h"
#include "intel_pat.h"
#include "version.h"
#include "xe_eudebug.h"
#include "xe_ioctl.h"
#include "xe/xe_query.h"

struct debugger_fd_entry {
	int fd;
	struct igt_list_head link;
};

static IGT_LIST_HEAD(active_debugger_fds);
static pthread_mutex_t active_debugger_fds_lock = PTHREAD_MUTEX_INITIALIZER;

static void register_debugger_fd(int fd)
{
	struct debugger_fd_entry *entry;

	entry = calloc(1, sizeof(*entry));
	igt_assert(entry);
	entry->fd = fd;
	IGT_INIT_LIST_HEAD(&entry->link);

	pthread_mutex_lock(&active_debugger_fds_lock);
	igt_list_add(&entry->link, &active_debugger_fds);
	pthread_mutex_unlock(&active_debugger_fds_lock);
}

static void unregister_debugger_fd(int fd)
{
	struct debugger_fd_entry *entry, *tmp;

	pthread_mutex_lock(&active_debugger_fds_lock);
	igt_list_for_each_entry_safe(entry, tmp, &active_debugger_fds, link) {
		if (entry->fd == fd) {
			igt_list_del(&entry->link);
			free(entry);
			break;
		}
	}
	pthread_mutex_unlock(&active_debugger_fds_lock);
}

static void close_all_debugger_fds(void)
{
	struct debugger_fd_entry *entry, *tmp;

	pthread_mutex_lock(&active_debugger_fds_lock);
	igt_list_for_each_entry_safe(entry, tmp, &active_debugger_fds, link) {
		igt_debug("closing leftover debugger fd %d\n", entry->fd);
		close(entry->fd);
		igt_list_del(&entry->link);
		free(entry);
	}
	pthread_mutex_unlock(&active_debugger_fds_lock);
}

/*
 * A subtest that fails leaves its debuggers and clients behind: the
 * worker thread keeps running its triggers and the client keeps running,
 * so a trigger failing later, for instance once the client is gone, is
 * reported against whichever subtest runs then. Track the live ones and
 * the subtest that created them, and reap the leftovers of earlier
 * subtests whenever a new debugger or client is created.
 */
static IGT_LIST_HEAD(live_debuggers);
static IGT_LIST_HEAD(live_clients);
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;

static char *current_owner(void)
{
	const char *subtest = igt_subtest_name();
	const char *dynamic = igt_dynamic_subtest_name();
	char *owner;

	igt_assert(asprintf(&owner, "%s/%s", subtest ?: "", dynamic ?: "") >= 0);

	return owner;
}

static void reap_debugger(struct xe_eudebug_debugger *d)
{
	enum xe_eudebug_debugger_worker_state state = READ_ONCE(d->worker_state);

	/*
	 * The worker only quits once its connection goes quiet or hangs up,
	 * which it does now that the client is gone.
	 */
	if (state == DEBUGGER_WORKER_RUNNING || state == DEBUGGER_WORKER_SHOULD_QUIT)
		WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_SHOULD_QUIT);
	if (d->worker_joinable) {
		pthread_join(d->worker_thread, NULL);
		d->worker_joinable = false;
	}
	WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_FINISHED);

	if (d->target_pid)
		xe_eudebug_debugger_detach(d);
}

static void reap_client(struct xe_eudebug_client *c)
{
	WRITE_ONCE(c->done, 1);

	if (c->pid) {
		kill(c->pid, SIGKILL);
		waitpid(c->pid, NULL, 0);
		c->pid = 0;
	}
}

static void reap_leftovers(void)
{
	struct xe_eudebug_debugger *d, *dtmp;
	struct xe_eudebug_client *c, *ctmp;
	IGT_LIST_HEAD(debuggers);
	IGT_LIST_HEAD(clients);
	char *owner = current_owner();

	pthread_mutex_lock(&live_lock);
	igt_list_for_each_entry_safe(d, dtmp, &live_debuggers, live_link) {
		if (strcmp(d->owner, owner))
			igt_list_move(&d->live_link, &debuggers);
	}
	igt_list_for_each_entry_safe(c, ctmp, &live_clients, live_link) {
		if (strcmp(c->owner, owner))
			igt_list_move(&c->live_link, &clients);
	}
	pthread_mutex_unlock(&live_lock);
	free(owner);

	/* No trigger may run once the clients start going away */
	igt_list_for_each_entry(d, &debuggers, live_link) {
		igt_info("reaping debugger left over from %s\n", d->owner);
		WRITE_ONCE(d->abandoned, true);
	}

	igt_list_for_each_entry(c, &clients, live_link) {
		igt_info("reaping client left over from %s\n", c->owner);
		reap_client(c);
	}

	igt_list_for_each_entry_safe(d, dtmp, &debuggers, live_link) {
		reap_debugger(d);
		IGT_INIT_LIST_HEAD(&d->live_link);
		xe_eudebug_debugger_destroy(d);
	}

	igt_list_for_each_entry_safe(c, ctmp, &clients, live_link) {
		IGT_INIT_LIST_HEAD(&c->live_link);
		xe_eudebug_client_destroy(c);
	}
}

static void live_add(struct igt_list_head *link, struct igt_list_head *list, char **owner)
{
	*owner = current_owner();

	pthread_mutex_lock(&live_lock);
	igt_list_add(link, list);
	pthread_mutex_unlock(&live_lock);
}

static void live_del(struct igt_list_head *link, char *owner)
{
	pthread_mutex_lock(&live_lock);
	igt_list_del_init(link);
	pthread_mutex_unlock(&live_lock);

	free(owner);
}

struct event_trigger {
	xe_eudebug_trigger_fn fn;
	int type;
	struct igt_list_head link;
};

struct seqno_list_entry {
	struct igt_list_head link;
	uint64_t seqno;
};

struct match_dto {
	struct prelim_drm_xe_eudebug_event *target;
	struct igt_list_head *seqno_list;
	uint32_t filter;

	/* store latest 'EVENT_VM_BIND' seqno */
	uint64_t *bind_seqno;
	/* latest vm_bind_op seqno matching bind_seqno */
	uint64_t *bind_op_seqno;
};

#define TOKEN_NONE  0
#define CLIENT_PID  1
#define CLIENT_FD   2
#define CLIENT_RUN  3
#define CLIENT_FINI 4
#define CLIENT_STOP 5
#define CLIENT_STAGE 6
#define DEBUGGER_STAGE 7

static const char *token_to_str(uint64_t token)
{
	static const char * const s[] = {
		"none",
		"client pid",
		"client fd",
		"client run",
		"client fini",
		"client stop",
		"client stage",
		"debugger stage",
	};

	igt_assert(token);

	if (token >= ARRAY_SIZE(s)) {
		igt_warn("token outside of bounds %ld\n", token);
		return "unknown";
	}

	return s[token];
}

static const char *type_to_str(unsigned int type)
{
	switch (type) {
	case PRELIM_DRM_XE_EUDEBUG_EVENT_NONE:
		return "none";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_READ:
		return "read";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM:
		return "vm";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE:
		return "exec_queue";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND:
		return "vm_bind";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA:
		return "vm_bind_op_debug_data";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE:
		return "vm_bind_ufence";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION:
		return "attention";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_PAGEFAULT:
		return "pagefault";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST:
		return "sync_host";
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS:
		return "exec_queue_placements";
	}

	return "UNKNOWN";
}

static const char *event_type_to_str(struct prelim_drm_xe_eudebug_event *e, char *buf)
{
	sprintf(buf, "%s(%d)", type_to_str(e->type), e->type);

	return buf;
}

static const char *flags_to_str(unsigned int flags)
{
	if (flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
		if (flags & PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK)
			return "create|ack";
		else
			return "create";
	}
	if (flags & PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY)
		return "destroy";

	if (flags & PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE)
		return "state-change";

	igt_assert(!(flags & PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK));

	return "flags unknown";
}

static const char *eu_engine_class_to_str(uint16_t engine_class)
{
	switch (engine_class) {
	case DRM_XE_ENGINE_CLASS_COMPUTE:
		return "ccs";
	case DRM_XE_ENGINE_CLASS_RENDER:
		return "rcs";
	default:
		return "unsupported class";
	}
}

static const char *event_members_to_str(struct prelim_drm_xe_eudebug_event *e, char *buf)
{
	switch (e->type) {
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM: {
		struct prelim_drm_xe_eudebug_event_vm *evm = igt_container_of(e, evm, base);

		sprintf(buf, "vm_handle=%llu", evm->vm_handle);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE: {
		struct prelim_drm_xe_eudebug_event_exec_queue *ee = igt_container_of(e, ee, base);

		sprintf(buf, "vm_handle=%llu, "
			"exec_queue_handle=%llu, engine_class=%d, exec_queue_width=%d",
			ee->vm_handle,
			ee->exec_queue_handle, ee->engine_class, ee->width);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND: {
		struct prelim_drm_xe_eudebug_event_vm_bind *evmb = igt_container_of(e, evmb, base);

		sprintf(buf, "vm_handle=%llu, flags=0x%x, num_bind_ops=%u",
			evmb->vm_handle, evmb->flags, evmb->num_bind_ops);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA: {
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *op =
			igt_container_of(e, op, base);

		sprintf(buf, "vm_bind_ref_seqno=%lld, addr=%016llx, range=%llu",
			op->vm_bind_ref_seqno, op->addr, op->range);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE: {
		struct prelim_drm_xe_eudebug_event_vm_bind_ufence *f = igt_container_of(e, f, base);

		sprintf(buf, "vm_bind_ref_seqno=%lld", f->vm_bind_ref_seqno);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION: {
		struct prelim_drm_xe_eudebug_event_eu_attention *ea = igt_container_of(e, ea, base);

		sprintf(buf, "exec_queue_handle=%llu, "
			"lrc_handle=%llu, bitmask_size=%d",
			ea->exec_queue_handle,
			ea->lrc_handle, ea->bitmask_size);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_PAGEFAULT: {
		struct prelim_drm_xe_eudebug_event_pagefault *pf = igt_container_of(e, pf, base);

		sprintf(buf, "exec_queue_handle=%llu, "
			"lrc_handle=%llu, bitmask_size=%d, pagefault_address=0x%llx",
			pf->exec_queue_handle, pf->lrc_handle,
			pf->bitmask_size, pf->pagefault_address);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST: {
		struct prelim_drm_xe_eudebug_event_sync_host *es = (void *)e;

		sprintf(buf, "exec_queue_handle=%llu, lrc_handle=%llu",
			es->exec_queue_handle, es->lrc_handle);
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS: {
		struct prelim_drm_xe_eudebug_event_exec_queue_placements *ee = (void *)e;
		struct drm_xe_engine_class_instance *instances = (void *)(ee->instances);
		int i, l;

		l = sprintf(buf, "vm_handle=%llu, "
			    "exec_queue_handle=%llu, lrc_handle=%llu, "
			    "num_placements=%d, gt_id=%d, mask=[",
			    ee->vm_handle,
			    ee->exec_queue_handle, ee->lrc_handle,
			    ee->num_placements, instances[0].gt_id);

		for (i = 0; i < ee->num_placements; i++)
			l += sprintf(buf + l, "%s%d pad%d, ",
				     eu_engine_class_to_str(instances[i].engine_class),
				     instances[i].engine_instance, instances[i].pad);
		buf[l - 2] = ']';

		break;
	}
	default:
		strcpy(buf, "<...>");
	}

	return buf;
}

/**
 * xe_eudebug_event_to_str:
 * @e: pointer to event
 * @buf: target to write string representation of @e
 * @len: size of target buffer @buf
 *
 * Creates string representation for given event.
 *
 * Returns: the written input buffer pointed by @buf.
 */
const char *xe_eudebug_event_to_str(struct prelim_drm_xe_eudebug_event *e, char *buf, size_t len)
{
	char a[256];
	char b[256];

	igt_assert(e);
	igt_assert(buf);

	snprintf(buf, len, "(%llu) %15s:%s: %s",
		 e->seqno,
		 event_type_to_str(e, a),
		 flags_to_str(e->flags),
		 event_members_to_str(e, b));

	return buf;
}

static void catch_child_failure(void)
{
	pid_t pid;
	int status;

	pid = waitpid(-1, &status, WNOHANG);

	if (pid == 0 || pid == -1)
		return;

	if (!WIFEXITED(status))
		return;

	igt_assert_f(WEXITSTATUS(status) == 0, "Client failed!\n");
}

static int safe_pipe_read(int pipe[2], void *buf, int nbytes, int timeout_ms)
{
	int ret;
	int t = 0;
	struct pollfd r = {
		.fd = pipe[0],
		.events = POLLIN,
		.revents = 0
	};

	/* When child fails we may get stuck forever. Check whether
	 * the child process ended with an error.
	 */
	do {
		const int interval_ms = 1000;

		ret = poll(&r, 1, interval_ms);
		if (!ret) {
			catch_child_failure();
			t += interval_ms;
		} else if (ret == -1) {
			if (errno == EINTR) {
				ret = 0;
				continue;
			}
			return -errno;
		}

		if (ret == 1) {
			if (r.revents == POLLIN)
				return read(pipe[0], buf, nbytes);

			if (r.revents & ~POLLIN) {
				igt_debug("pipe read failed: %s%s (0x%x)\n",
					  r.revents & POLLHUP ? "pipe closed" : "",
					  r.revents & POLLERR ? "poll error" : "",
					  r.revents);
				return -EIO;
			}
		}
	} while (!ret && t < timeout_ms);

	return -ETIMEDOUT;
}

static void pipe_signal(int pipe[2], uint64_t token)
{
	/* Skip signaling if pipe was already closed */
	if (pipe[1] >= 0)
		igt_assert(write(pipe[1], &token, sizeof(token)) == sizeof(token));
}

static void pipe_close(int pipe[2])
{
	if (pipe[0] >= 0) {
		igt_assert_eq(close(pipe[0]), 0);
		pipe[0] = -1;
	}

	if (pipe[1] >= 0) {
		igt_assert_eq(close(pipe[1]), 0);
		pipe[1] = -1;
	}
}

#define DEAD_CLIENT 0xccccdead

static uint64_t __wait_token(int pipe[2], const uint64_t token, int timeout_ms)
{
	uint64_t in;
	int ret;

	ret = safe_pipe_read(pipe, &in, sizeof(in), timeout_ms);
	if (ret < 0) {
		igt_debug("safe_pipe_read failed with error: %d waiting for token '%s:(%" PRId64 ")'\n",
			  ret, token_to_str(token), token);
		return DEAD_CLIENT;
	} else if (ret == 0) {
		igt_debug("safe_pipe_read failed: EOF\n");
		return DEAD_CLIENT;
	}

	igt_assert_eq(in, token);

	ret = safe_pipe_read(pipe, &in, sizeof(in), timeout_ms);
	if (ret < 0) {
		igt_debug("safe_pipe_read failed with error: %d waiting for token '%s:(%" PRId64 ")'\n",
			  ret, token_to_str(token), token);
		return DEAD_CLIENT;
	} else if (ret == 0) {
		igt_debug("safe_pipe_read failed: EOF\n");
		return DEAD_CLIENT;
	}

	return in;
}

static uint64_t client_wait_token(struct xe_eudebug_client *c, const uint64_t token)
{
	uint64_t ret = 0;

	igt_debug("client: %d waiting for token '%s'\n", getpid(), token_to_str(token));

	ret = __wait_token(c->p_in, token, c->timeout_ms);
	if (ret == DEAD_CLIENT)
		igt_assert(c->allow_dead_client);

	return ret;
}

static uint64_t wait_from_client(struct xe_eudebug_client *c, const uint64_t token)
{
	uint64_t ret = 0;

	igt_debug("debugger: %d waiting for token '%s' from %d\n", getpid(), token_to_str(token), c->pid);

	ret = __wait_token(c->p_out, token, c->timeout_ms);
	if (ret == DEAD_CLIENT)
		igt_assert(c->allow_dead_client);

	return ret;
}

static void token_signal(int pipe[2], const uint64_t token, const uint64_t value)
{
	igt_debug("%d signalling token '%s' with value '%ld'\n",
		  getpid(), token_to_str(token), value);

	pipe_signal(pipe, token);
	pipe_signal(pipe, value);
}

static void client_signal(struct xe_eudebug_client *c,
			  const uint64_t token,
			  const uint64_t value)
{
	token_signal(c->p_out, token, value);
}

static int open_pidfd(int tgid)
{
	int pidfd;

	pidfd = syscall(SYS_pidfd_open, tgid, 0);
	if (pidfd < 0) {
		pidfd = -errno;
		igt_debug("failed to open pidfd for tgid=%d: %s\n", tgid, strerror(-pidfd));
	}

	return pidfd;
}

/* Helper function to acquire a file descriptor from a target process using pidfd_getfd */
static int pidfd_getfd(int pidfd, int target_fd)
{
	int my_fd;

	my_fd = syscall(SYS_pidfd_getfd, pidfd, target_fd, 0);
	if (my_fd < 0) {
		my_fd = -errno;
		igt_debug("failed to get fd=%d for pidfd=%d: %s\n", target_fd, pidfd,
			  strerror(-my_fd));
	}

	return my_fd;
}

static int is_drm_fd(const char *path, const char *fname)
{
	char line[256];
	char fullname[4096];
	FILE *file;
	int is_xe = 0;

	snprintf(fullname, sizeof(fullname), "%s/%s", path, fname);

	file = fopen(fullname, "r");
	if (!file) {
		igt_debug("cannot open %s: %s\n", fullname, strerror(errno));
		return 0;
	}

	while (fgets(line, sizeof(line), file)) {
		if (strstr(line, "drm-driver:\txe")) {
			is_xe = 1;
			break;
		}
	}

	fclose(file);

	return is_xe;
}

static int scan_fdinfo_for_xe_client(pid_t pid)
{
	char fdinfo_dir[64];
	DIR *dir;
	struct dirent *entry;
	int fd = -1;
	int drm_fd = -1;

	snprintf(fdinfo_dir, sizeof(fdinfo_dir), "/proc/%d/fdinfo", pid);

	dir = opendir(fdinfo_dir);
	if (!dir) {
		igt_debug("failed to open %s: %s\n", fdinfo_dir, strerror(errno));
		return -1;
	}

	/* XXX we want last fd as it is most recent */
	while ((entry = readdir(dir))) {
		char *endptr;

		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;

		fd = strtol(entry->d_name, &endptr, 10);
		if (*endptr != '\0' || fd < 0) {
			continue;
		}

		if (is_drm_fd(fdinfo_dir, entry->d_name)) {
			igt_debug("%s is drm fd\n", entry->d_name);
			drm_fd = fd;
		}
	}

	closedir(dir);

	return drm_fd;
}

/* Get fd for this process for pid:target_fd */
static int get_fd_for_target(pid_t pid, int targetfd)
{
	int pidfd;
	int myfd;

	pidfd = open_pidfd(pid);
	if (pidfd < 0)
		return pidfd;

	myfd = pidfd_getfd(pidfd, targetfd);
	close(pidfd);
	if (myfd < 0)
		return myfd;

	igt_debug("my pid %d:%d now mapped to remote %d:%d\n",
		  getpid(), myfd,
		  pid, targetfd);

	return myfd;
}

int xe_eudebug_fd_for_pid(pid_t pid)
{
	int client_fd;

	client_fd = scan_fdinfo_for_xe_client(pid);
	if (client_fd < 0)
		return client_fd;

	return get_fd_for_target(pid, client_fd);
}

/*
 * The eudebug ioctls live on the connection fd, in a number space of their
 * own, so a kernel that implements a different revision of
 * xe_drm_prelim.h than this build was compiled against still accepts the
 * connect ioctl and only fails once a command is issued on the connection.
 * That surfaces as ENOTTY from whatever the test happens to call first,
 * which looks like a driver bug rather than a version mismatch.
 *
 * Probe once here with a request the kernel rejects before doing anything
 * (a len smaller than the base event), so that the mismatch is reported
 * where it can be understood.
 */
static void assert_eudebug_uapi_match(int debugfd)
{
	struct prelim_drm_xe_eudebug_event event = {
		.type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ,
		.len = 0,
	};

	if (igt_ioctl(debugfd, PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT, &event) == 0)
		return;

	igt_assert_f(errno != ENOTTY,
		     "kernel does not know PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT (0x%lx): "
		     "this IGT was built against a different xe_drm_prelim.h than "
		     "the running kernel implements, rebuild IGT against it\n",
		     (unsigned long)PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT);
}

static int __xe_eudebug_connect_fd(int my_fd, int target_fd, uint32_t flags)
{
	struct prelim_v2_drm_xe_eudebug_connect param = {
		.flags = flags,
		.fd = target_fd,
	};
	int debugfd;

	debugfd = igt_ioctl(my_fd, PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT, &param);

	if (debugfd < 0)
		return -errno;

	assert_eudebug_uapi_match(debugfd);

	return debugfd;
}

static void event_log_write_to_fd(struct xe_eudebug_event_log *l, int fd)
{
	igt_assert_eq(write(fd, &l->head, sizeof(l->head)),
		      sizeof(l->head));

	igt_assert_eq(write(fd, l->log, l->head), l->head);
}

static void read_all(int fd, void *buf, size_t nbytes)
{
	ssize_t remaining_size = nbytes;
	ssize_t current_size = 0;
	ssize_t read_size = 0;

	do {
		read_size = read(fd, buf + current_size, remaining_size);
		igt_assert_f(read_size >= 0, "read failed: %s\n", strerror(errno));

		current_size += read_size;
		remaining_size -= read_size;
	} while (remaining_size > 0 && read_size > 0);

	igt_assert_eq(current_size, nbytes);
}

static void xe_eudebug_client_read_log(struct xe_eudebug_client *c)
{
	struct xe_eudebug_event_log *l = c->log;
	int fd = c->p_out[0];

	read_all(fd, &l->head, sizeof(l->head));
	igt_assert_lt(l->head, l->max_size);

	read_all(fd, l->log, l->head);
	l->peak = max(l->peak, l->head);
}

typedef int (*cmp_fn_t)(struct prelim_drm_xe_eudebug_event *, void *);

static struct prelim_drm_xe_eudebug_event *
event_cmp(struct xe_eudebug_event_log *l,
	  struct prelim_drm_xe_eudebug_event *current,
	  cmp_fn_t match,
	  void *data)
{
	struct prelim_drm_xe_eudebug_event *e = current;

	xe_eudebug_for_each_event(e, l) {
		if (match(e, data))
			return e;
	}

	return NULL;
}

static int match_type_and_flags(struct prelim_drm_xe_eudebug_event *a, void *data)
{
	struct prelim_drm_xe_eudebug_event *b = data;

	if (a->type == b->type &&
	    a->flags == b->flags)
		return 1;

	return 0;
}

static int match_fields(struct prelim_drm_xe_eudebug_event *a, void *data)
{
	struct prelim_drm_xe_eudebug_event *b = data;
	int ret = 0;

	ret = match_type_and_flags(a, data);
	if (!ret)
		return ret;

	ret = 0;

	switch (a->type) {
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE: {
		struct prelim_drm_xe_eudebug_event_exec_queue *ae = igt_container_of(a, ae, base);
		struct prelim_drm_xe_eudebug_event_exec_queue *be = igt_container_of(b, be, base);

		if (ae->engine_class == be->engine_class && ae->width == be->width)
			ret = 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND: {
		struct prelim_drm_xe_eudebug_event_vm_bind *ea = igt_container_of(a, ea, base);
		struct prelim_drm_xe_eudebug_event_vm_bind *eb = igt_container_of(b, eb, base);

		if (ea->num_bind_ops == eb->num_bind_ops)
			ret = 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA: {
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *ea =
			igt_container_of(a, ea, base);
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eb =
			igt_container_of(b, eb, base);

		if (ea->addr == eb->addr && ea->range == eb->range)
			ret = 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS: {
		struct prelim_drm_xe_eudebug_event_exec_queue_placements *ae = (void *)a;
		struct prelim_drm_xe_eudebug_event_exec_queue_placements *be = (void *)b;

		if (ae->num_placements == be->num_placements &&
		    memcmp(ae->instances, be->instances,
			   sizeof(*be->instances) * ae->num_placements) == 0)
			ret = 1;

		break;
	}
	default:
		ret = 1;
		break;
	}

	return ret;
}

static int match_client_handle(struct prelim_drm_xe_eudebug_event *e, void *data)
{
	struct match_dto *md = data;
	uint64_t *bind_seqno = md->bind_seqno;
	uint64_t *bind_op_seqno = md->bind_op_seqno;

	if (XE_EUDEBUG_EVENT_IS_FILTERED(e->type, md->filter))
		return 0;

	switch (e->type) {
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM:
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE:
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS:
		return 1;

	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND: {
		struct prelim_drm_xe_eudebug_event_vm_bind *evmb = igt_container_of(e, evmb, base);

		*bind_seqno = evmb->base.seqno;
		return 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA: {
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *eo = igt_container_of(e, eo, base);

		if (eo->vm_bind_ref_seqno == *bind_seqno) {
			*bind_op_seqno = eo->base.seqno;
			return 1;
		}
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE: {
		struct prelim_drm_xe_eudebug_event_vm_bind_ufence *ef = igt_container_of(e, ef, base);

		if (ef->vm_bind_ref_seqno == *bind_seqno)
			return 1;

		break;
	}
	default:
		break;
	}

	return 0;
}

static int match_opposite_resource(struct prelim_drm_xe_eudebug_event *e, void *data)
{
	struct prelim_drm_xe_eudebug_event *d = data;
	int ret;

	d->flags ^= PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE | PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY;
	d->flags &= ~(PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK);
	ret = match_type_and_flags(e, data);
	d->flags ^= PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE | PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY;

	if (!ret)
		return 0;

	switch (e->type) {
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM: {
		struct prelim_drm_xe_eudebug_event_vm *vm = igt_container_of(e, vm, base);
		struct prelim_drm_xe_eudebug_event_vm *filter = data;

		if (vm->vm_handle == filter->vm_handle)
			return 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE: {
		struct prelim_drm_xe_eudebug_event_exec_queue *ee = igt_container_of(e, ee, base);
		struct prelim_drm_xe_eudebug_event_exec_queue *filter = data;

		if (ee->exec_queue_handle == filter->exec_queue_handle)
			return 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND: {
		struct prelim_drm_xe_eudebug_event_vm_bind *evmb = igt_container_of(e, evmb, base);
		struct prelim_drm_xe_eudebug_event_vm_bind *filter = data;

		if (evmb->vm_handle == filter->vm_handle &&
		    evmb->num_bind_ops == filter->num_bind_ops)
			return 1;
		break;
	}
	case PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA: {
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *avmb =
			igt_container_of(e, avmb, base);
		struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *filter = data;

		if (avmb->addr == filter->addr &&
		    avmb->range == filter->range)
			return 1;
		break;
	}
	default:
		break;
	}
	return 0;
}

static int match_full(struct prelim_drm_xe_eudebug_event *e, void *data)
{
	struct seqno_list_entry *sl;
	struct match_dto *md = (void *)data;
	int ret = 0;

	ret = match_client_handle(e, md);
	if (!ret)
		return 0;

	ret = match_fields(e, md->target);
	if (!ret)
		return 0;

	igt_list_for_each_entry(sl, md->seqno_list, link) {
		if (sl->seqno == e->seqno)
			return 0;
	}

	return 1;
}

static struct prelim_drm_xe_eudebug_event *
event_type_match(struct xe_eudebug_event_log *l,
		 struct prelim_drm_xe_eudebug_event *target,
		 struct prelim_drm_xe_eudebug_event *current)
{
	return event_cmp(l, current, match_type_and_flags, target);
}

static struct prelim_drm_xe_eudebug_event *
client_match(struct xe_eudebug_event_log *l,
	     struct prelim_drm_xe_eudebug_event *current,
	     uint32_t filter,
	     uint64_t *bind_seqno,
	     uint64_t *bind_op_seqno)
{
	struct match_dto md = {
		.filter = filter,
		.bind_seqno = bind_seqno,
		.bind_op_seqno = bind_op_seqno,
	};

	return event_cmp(l, current, match_client_handle, &md);
}

static struct prelim_drm_xe_eudebug_event *
opposite_event_match(struct xe_eudebug_event_log *l,
		     struct prelim_drm_xe_eudebug_event *target,
		     struct prelim_drm_xe_eudebug_event *current)
{
	return event_cmp(l, current, match_opposite_resource, target);
}

static struct prelim_drm_xe_eudebug_event *
event_match(struct xe_eudebug_event_log *l,
	    struct prelim_drm_xe_eudebug_event *target,
	    struct igt_list_head *seqno_list,
	    uint64_t *bind_seqno,
	    uint64_t *bind_op_seqno)
{
	struct match_dto md = {
		.target = target,
		.seqno_list = seqno_list,
		.bind_seqno = bind_seqno,
		.bind_op_seqno = bind_op_seqno,
	};

	return event_cmp(l, NULL, match_full, &md);
}

static void compare_client(struct xe_eudebug_event_log *log1,
			   struct xe_eudebug_event_log *log2,
			   uint32_t filter)
{
	uint64_t cbs = 0, dbs = 0, cbso = 0, dbso = 0;

	struct igt_list_head matched_seqno_list;
	struct prelim_drm_xe_eudebug_event *evptr1, *evptr2;
	struct seqno_list_entry *entry, *tmp;

	evptr1 = NULL;
	evptr2 = NULL;
	IGT_INIT_LIST_HEAD(&matched_seqno_list);

	do {
		evptr1 = client_match(log1, evptr1, filter, &cbs, &cbso);
		if (!evptr1)
			break;

		evptr2 = event_match(log2, evptr1, &matched_seqno_list,
				     &dbs, &dbso);

		igt_assert_f(evptr2, "%s (%llu): no matching event type %u found for client\n",
			     log1->name,
			     evptr1->seqno,
			     evptr1->type);

		igt_debug("comparing %s %llu vs %s %llu\n",
			  log1->name, evptr1->seqno, log2->name, evptr2->seqno);

		/*
		 * Store the seqno of the event that was matched above,
		 * inside 'matched_seqno_list', to avoid it getting matched
		 * by subsequent 'event_match' calls.
		 */
		entry = malloc(sizeof(*entry));
		entry->seqno = evptr2->seqno;
		igt_list_add(&entry->link, &matched_seqno_list);
	} while (evptr1);

	igt_list_for_each_entry_safe(entry, tmp, &matched_seqno_list, link)
		free(entry);
}

/**
 * xe_eudebug_event_log_find_seqno:
 * @l: event log pointer
 * @seqno: seqno of event to be found
 *
 * Finds the event with given seqno in the event log.
 *
 * Returns: pointer to the event with given seqno within @l or NULL seqno is
 * not present.
 */
struct prelim_drm_xe_eudebug_event *
xe_eudebug_event_log_find_seqno(struct xe_eudebug_event_log *l, uint64_t seqno)
{
	struct prelim_drm_xe_eudebug_event *e = NULL, *found = NULL;

	igt_assert(l);
	igt_assert_neq(seqno, 0);
	/*
	 * Try to catch if seqno is corrupted and prevent too long tests,
	 * as our post processing of events is not optimized.
	 */
	igt_assert_lt(seqno, 10 * 1000 * 1000);

	xe_eudebug_for_each_event(e, l) {
		if (e->seqno == seqno) {
			if (found) {
				igt_warn("Found multiple events with the same seqno %" PRIu64 "\n",
					 seqno);
				xe_eudebug_event_log_print(l, false);
				igt_assert(!found);
			}
			found = e;
		}
	}

	return found;
}

static void event_log_free(struct xe_eudebug_event_log *l)
{
	pthread_mutex_destroy(&l->lock);
	free(l->log);
	free(l);
}

static void event_log_sort(struct xe_eudebug_event_log *l)
{
	struct xe_eudebug_event_log *tmp;
	struct prelim_drm_xe_eudebug_event *e = NULL;
	uint64_t first_seqno = UINT64_MAX;
	uint64_t last_seqno = 0;
	uint64_t events = 0, added = 0;
	uint64_t i;

	xe_eudebug_for_each_event(e, l) {
		if (e->seqno > last_seqno)
			last_seqno = e->seqno;

		if (e->seqno < first_seqno)
			first_seqno = e->seqno;

		events++;
	}

	if (!events)
		return;

	tmp = xe_eudebug_event_log_create("tmp", l->max_size);

	for (i = first_seqno; i <= last_seqno; i++) {
		e = xe_eudebug_event_log_find_seqno(l, i);
		if (e) {
			xe_eudebug_event_log_write(tmp, e);
			added++;
		}
	}

	igt_assert_eq(events, added);
	igt_assert_eq(tmp->head, l->head);

	memcpy(l->log, tmp->log, tmp->head);

	event_log_free(tmp);
}

/**
 * xe_eudebug_event_log_create:
 * @name: event log identifier
 * @max_size: maximum size of created log
 *
 * Function creates an Eu Debugger event log with size equal to @max_size.
 *
 * Returns: pointer to just created log
 */
#define MAX_EVENT_LOG_SIZE (32 * 1024 * 1024)
struct xe_eudebug_event_log *xe_eudebug_event_log_create(const char *name, unsigned int max_size)
{
	struct xe_eudebug_event_log *l;

	igt_assert(name);

	l = calloc(1, sizeof(*l));
	igt_assert(l);
	l->log = calloc(1, max_size);
	igt_assert(l->log);
	l->max_size = max_size;
	strncpy(l->name, name, sizeof(l->name) - 1);
	pthread_mutex_init(&l->lock, NULL);

	return l;
}

/**
 * xe_eudebug_event_log_destroy:
 * @l: event log pointer
 *
 * Frees given event log @l.
 */
void xe_eudebug_event_log_destroy(struct xe_eudebug_event_log *l)
{
	struct prelim_drm_xe_eudebug_event *e = NULL;
	unsigned int events = 0;

	igt_assert(l);

	xe_eudebug_for_each_event(e, l)
		events++;

	igt_debug("%s event log: %u events in %u bytes, peak %u of %u bytes (%u%%)\n",
		  l->name, events, l->head, l->peak, l->max_size,
		  (unsigned int)((uint64_t)l->peak * 100 / l->max_size));

	event_log_free(l);
}

/**
 * xe_eudebug_event_log_reset:
 * @l: event log pointer
 *
 * Drops all events from the event log @l, leaving it empty for reuse. The
 * peak usage of @l is kept.
 */
void xe_eudebug_event_log_reset(struct xe_eudebug_event_log *l)
{
	igt_assert(l);

	pthread_mutex_lock(&l->lock);
	l->head = 0;
	pthread_mutex_unlock(&l->lock);
}

/**
 * xe_eudebug_event_log_write:
 * @l: event log pointer
 * @e: event to be written to event log
 *
 * Writes event @e to the event log, thread-safe.
 */
void xe_eudebug_event_log_write(struct xe_eudebug_event_log *l, struct prelim_drm_xe_eudebug_event *e)
{
	igt_assert(l);
	igt_assert(e);
	igt_assert(e->seqno);
	/*
	 * Try to catch if seqno is corrupted and prevent too long tests,
	 * as our post processing of events is not optimized.
	 */
	igt_assert_lt(e->seqno, 10 * 1000 * 1000);

	pthread_mutex_lock(&l->lock);
	igt_assert_lt(l->head + e->len, l->max_size);
	memcpy(l->log + l->head, e, e->len);
	l->head += e->len;
	l->peak = max(l->peak, l->head);
	pthread_mutex_unlock(&l->lock);
}

/**
 * xe_eudebug_event_log_print:
 * @l: event log pointer
 * @debug: when true function uses igt_debug instead of igt_info.
 *
 * Prints given event log.
 */
void
xe_eudebug_event_log_print(struct xe_eudebug_event_log *l, bool debug)
{
	struct prelim_drm_xe_eudebug_event *e = NULL;
	int level = debug ? IGT_LOG_DEBUG : IGT_LOG_INFO;
	char str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];

	igt_assert(l);

	igt_log(IGT_LOG_DOMAIN, level,
		"event log '%s' (%u bytes):\n", l->name, l->head);

	xe_eudebug_for_each_event(e, l) {
		xe_eudebug_event_to_str(e, str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
		igt_log(IGT_LOG_DOMAIN, level, "%s\n", str);
	}
}

/**
 * xe_eudebug_event_log_compare:
 * @a: event log pointer
 * @b: event log pointer
 * @filter: mask that represents events to be skipped during comparison, useful
 * for events like 'VM_BIND' since they can be asymmetric.
 *
 * Compares and asserts event logs @a, @b if the event
 * sequence matches.
 */
void xe_eudebug_event_log_compare(struct xe_eudebug_event_log *log1,
				  struct xe_eudebug_event_log *log2,
				  uint32_t filter)
{
	struct prelim_drm_xe_eudebug_event *ev1 = NULL;

	igt_assert(log1);
	igt_assert(log2);

	if (filter == XE_EUDEBUG_FILTER_ALL) {
		igt_debug("info: filtering everything, skipping compare\n");
		return;
	}

	xe_eudebug_for_each_event(ev1, log1) {
		struct prelim_drm_xe_eudebug_event *ev2 = NULL;

		if (XE_EUDEBUG_EVENT_IS_FILTERED(ev1->type, filter))
			continue;

		ev2 = event_type_match(log2, ev1, ev2);
		if (!ev2)
			igt_debug("match failed to find type %d, seqno %llu\n",
				  ev1->type, ev1->seqno);

		igt_assert(ev2);
	}

	compare_client(log1, log2, filter);
	compare_client(log2, log1, filter);
}

static bool exec_queue_opposite_matching(const struct prelim_drm_xe_eudebug_event *create,
					 const struct prelim_drm_xe_eudebug_event *destroy)
{
	const struct prelim_drm_xe_eudebug_event_exec_queue *c = (const void *)create;
	const struct prelim_drm_xe_eudebug_event_exec_queue *d = (const void *)destroy;
	const size_t off = offsetof(struct prelim_drm_xe_eudebug_event_exec_queue,
				    exec_queue_handle);

	/*
	 * An exec queue holds a reference to its vm, so it can outlive it.
	 * The destroy event then has no vm handle to name and reports zero,
	 * while the create event named the vm that was still there.
	 */
	if (d->vm_handle && d->vm_handle != c->vm_handle)
		return false;

	return memcmp((const uint8_t *)d + off, (const uint8_t *)c + off,
		      destroy->len - off) == 0;
}

/**
 * xe_eudebug_event_log_match_opposite:
 * @l: event log pointer
 * @filter: mask that represents events to be skipped during comparison, useful
 * for events like 'VM_BIND' since they can be asymmetric
 *
 * Matches and asserts content of all opposite events (create vs destroy).
 */
void
xe_eudebug_event_log_match_opposite(struct xe_eudebug_event_log *l, uint32_t filter)
{
	struct prelim_drm_xe_eudebug_event *ev1 = NULL;
	struct prelim_drm_xe_eudebug_event *ev2 = NULL;

	igt_assert(l);

	xe_eudebug_for_each_event(ev1, l) {
		if (ev1->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE) {
			uint8_t offset = sizeof(struct prelim_drm_xe_eudebug_event);
			int opposite_matching;

			if (XE_EUDEBUG_EVENT_IS_FILTERED(ev1->type, filter))
				continue;

			/* No opposite matching for binds */
			if (ev1->type == PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND ||
			    ev1->type == PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA ||
			    ev1->type == PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE ||
			    ev1->type == PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS)
				continue;

			ev2 = opposite_event_match(l, ev1, ev1);

			igt_assert_f(ev2, "no opposite event of type %u found\n", ev1->type);

			igt_assert_eq(ev1->len, ev2->len);
			if (ev1->type == PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE)
				opposite_matching = exec_queue_opposite_matching(ev1, ev2);
			else
				opposite_matching = memcmp((uint8_t *)ev2 + offset,
							   (uint8_t *)ev1 + offset,
							   ev2->len - offset) == 0;

			igt_assert_f(opposite_matching,
				     "%s: create|destroy event not maching (%llu) vs (%llu)\n",
				     l->name, ev2->seqno, ev1->seqno);
		}
	}
}

static void debugger_run_triggers(struct xe_eudebug_debugger *d,
				  struct prelim_drm_xe_eudebug_event *e)
{
	struct event_trigger *t;

	/* A leftover from an earlier subtest must not fail the current one */
	if (READ_ONCE(d->abandoned))
		return;

	igt_list_for_each_entry(t, &d->triggers, link) {
		if (e->type == t->type)
			t->fn(d, e);
	}
}

static int
xe_eudebug_read_event(int fd, struct prelim_drm_xe_eudebug_event *event)
{
	int ret;

	event->type = PRELIM_DRM_XE_EUDEBUG_EVENT_READ;
	event->flags = 0;
	event->len = MAX_EVENT_SIZE;
	event->seqno = 0;

	ret = igt_ioctl(fd, PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT, event);
	if (ret < 0)
		return -errno;

	return ret;
}

static void debugger_signal_handler(int sig, siginfo_t *info, void *context)
{
	struct xe_eudebug_debugger *d = info->si_ptr;

	igt_assert(d);

	d->received_signal = true;

	if (sig == SIGINT)
		d->received_sigint = true;
}

static void *debugger_worker_loop(void *data)
{
	uint8_t buf[MAX_EVENT_SIZE];
	struct prelim_drm_xe_eudebug_event *e = (void *)buf;
	struct xe_eudebug_debugger *d = data;
	struct pollfd p = {
		.events = POLLIN,
		.revents = 0,
	};
	int timeout_ms = 100, ret;
	struct sigaction sa = { 0 };

	igt_assert(d->master_fd >= 0);

	igt_assert_eq(sigaction(SIGINT, NULL, &sa), 0);
	sa.sa_sigaction = debugger_signal_handler;
	sa.sa_flags |= SA_SIGINFO;
	igt_assert_eq(sigaction(SIGINT, &sa, NULL), 0);

	igt_assert_eq(sigaction(SIGTERM, NULL, &sa), 0);
	sa.sa_sigaction = debugger_signal_handler;
	sa.sa_flags |= SA_SIGINFO;
	igt_assert_eq(sigaction(SIGTERM, &sa, NULL), 0);

	WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_RUNNING);

	do {
		p.fd = d->fd;
		p.revents = 0;

		ret = poll(&p, 1, timeout_ms);
		if (d->received_sigint) {
			d->handled_sigint = true;
			pthread_exit(NULL);
		}

		if (ret == -1) {
			if (d->received_signal) {
				d->received_signal = false;

				if (errno == EINTR)
					continue;
			}

			igt_info("poll failed with errno %d\n", errno);
			goto out;
		}

		/* only exit after timeout to not miss events */
		if (ret == 0 &&
		    READ_ONCE(d->worker_state) != DEBUGGER_WORKER_RUNNING) {
			igt_debug("debugger worker quitting with state %d\n",
				  READ_ONCE(d->worker_state));
			goto out;
		}

		if (ret == 1 && p.revents & POLLIN) {
			int err = xe_eudebug_read_event(d->fd, e);

			if (!err) {
				++d->event_count;

				xe_eudebug_event_log_write(d->log, e);
				debugger_run_triggers(d, e);
			} else {
				igt_debug("xe_eudebug_read_event returned %d\n", err);
			}
		}

		if (ret == 1 && p.revents & POLLHUP) {
			igt_info("debugger connection hangup\n");
			goto out;
		}

		if (ret == 1 && p.revents & POLLNVAL) {
			igt_info("debugger fd invalid\n");
			goto out;
		}
	} while (1);

out:
	WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_FINISHED);

	igt_debug("debugger worker finished\n");

	return NULL;
}

/**
 * xe_eudebug_debugger_available:
 * @fd: Xe file descriptor
 *
 * Returns: true it debugger connection is available, false otherwise.
 */
bool xe_eudebug_debugger_available(int fd)
{
	struct prelim_v2_drm_xe_eudebug_connect param = { 0, };
	int debugfd;

	param.fd = fd;
	debugfd = igt_ioctl(fd, PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT, &param);
	if (debugfd >= 0)
		close(debugfd);

	return debugfd >= 0;
}

/**
 * xe_eudebug_debugger_create:
 * @master_fd: xe client used to open the debugger connection
 * @data: test's private data, allocated with MAP_SHARED | MAP_ANONYMOUS,
 * can be shared between client and debugger. Can be NULL.
 *
 * Returns: newly created xe_eudebug_debugger structure with its
 * event log initialized. Note that to open the connection
 * you need call @xe_eudebug_debugger_attach.
 */
struct xe_eudebug_debugger *
xe_eudebug_debugger_create(int master_fd, void *data)
{
	struct xe_eudebug_debugger *d;

	reap_leftovers();

	d = calloc(1, sizeof(*d));
	igt_assert(d);

	IGT_INIT_LIST_HEAD(&d->triggers);
	d->log = xe_eudebug_event_log_create("debugger", MAX_EVENT_LOG_SIZE);
	d->fd = -1;
	d->master_fd = master_fd;
	d->data = data;
	d->received_sigint = false;
	d->handled_sigint = false;
	d->received_signal = false;

	WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_INIT);

	live_add(&d->live_link, &live_debuggers, &d->owner);

	return d;
}

static void debugger_destroy_triggers(struct xe_eudebug_debugger *d)
{
	struct event_trigger *t, *tmp;

	igt_list_for_each_entry_safe(t, tmp, &d->triggers, link)
		free(t);
}

/**
 * xe_eudebug_debugger_destroy:
 * @d: pointer to the debugger
 *
 * Frees xe_eudebug_debugger structure pointed by @d. If the debugger
 * connection was still opened it terminates it.
 */
void xe_eudebug_debugger_destroy(struct xe_eudebug_debugger *d)
{
	live_del(&d->live_link, d->owner);

	if (d->worker_joinable)
		xe_eudebug_debugger_stop_worker(d);

	if (d->target_pid)
		xe_eudebug_debugger_detach(d);

	xe_eudebug_event_log_destroy(d->log);
	debugger_destroy_triggers(d);
	free(d);
}

/**
 * xe_eudebug_connect:
 * @master_fd: Xe client used to open the debugger connection
 * @target_fd: fd of the Xe client to connect to
 * @target_pid: pid of the owner of target_fd
 * @flags: optional connection flags
 *
 * Opens a Xe EU debugger connection to the Xe client described by target_pid and target_fd.
 *
 * Returns: a valid debugger fd if the debugger was successfully attached, -errno otherwise.
 */
int __xe_eudebug_connect(int master_fd, int target_fd, pid_t target_pid, int flags)
{
	int myfd, ret;

	myfd = get_fd_for_target(target_pid, target_fd);
	if (myfd < 0)
		return myfd;

	ret = __xe_eudebug_connect_fd(master_fd, myfd, flags);

	/*
	 * The connection does not need our copy of the target fd and
	 * keeping it would hold the target drm file open past the
	 * target's own close, masking the detach on target close.
	 */
	close(myfd);

	return ret;
}

/**
 * xe_eudebug_debugger_attach:
 * @d: pointer to the debugger
 * @c: pointer to the client
 *
 * Opens a Xe EU debugger connection to the Xe client described by @c. Asserts that the debugger
 * pointed by @d has no active session and that @c is valid. Logically associates the debugger
 * instance pointed by @d with the client pointed by @c.
 *
 * Returns: 0 if the debugger was successfully attached, -errno otherwise.
 */
int xe_eudebug_debugger_attach(struct xe_eudebug_debugger *d,
			       struct xe_eudebug_client *c)
{
	int ret;

	igt_assert_eq(d->fd, -1);
	igt_assert_neq(c->pid, 0);
	igt_assert(c->fd > 0);

	ret = __xe_eudebug_connect(d->master_fd, c->fd, c->pid, 0);
	if (ret < 0)
		return ret;

	d->fd = ret;
	register_debugger_fd(d->fd);

	d->target_pid = c->pid;
	d->target_fd = c->fd;
	d->p_client[0] = c->p_in[0];
	d->p_client[1] = c->p_in[1];

	return 0;
}

/**
 * xe_eudebug_debugger_detach:
 * @d: pointer to the debugger
 *
 * Closes previously opened xe eu debugger connection. Asserts if
 * the debugger has active session.
 */
void xe_eudebug_debugger_detach(struct xe_eudebug_debugger *d)
{
	igt_assert(d->target_pid);
	unregister_debugger_fd(d->fd);
	close(d->fd);
	d->target_pid = 0;
	d->target_fd = -1;
	d->fd = -1;
}

/**
 * xe_eudebug_debugger_add_trigger:
 * @d: pointer to the debugger
 * @type: the type of the event which activates the trigger
 * @fn: function to be called when event of @type was read by the debugger.
 *
 * Adds function @fn to the list of triggers activated when event of @type
 * has been read by worker.
 * Note: Triggers are activated by the worker.
 */
void xe_eudebug_debugger_add_trigger(struct xe_eudebug_debugger *d,
				     int type, xe_eudebug_trigger_fn fn)
{
	struct event_trigger *t;

	t = calloc(1, sizeof(*t));
	igt_assert(t);

	IGT_INIT_LIST_HEAD(&t->link);
	t->type = type;
	t->fn = fn;

	igt_list_add_tail(&t->link, &d->triggers);
	igt_debug("added trigger %p\n", t);
}

/**
 * xe_eudebug_debugger_remove_trigger:
 * @d: pointer to the debugger
 * @type: the type of the event which activates the trigger.
 * @fn: function to be removed when event of @type was read by the debugger.
 *
 * Removes function @fn from the list of triggers activated when event of
 * @type has been read by worker.
 */
void xe_eudebug_debugger_remove_trigger(struct xe_eudebug_debugger *d,
					int type, xe_eudebug_trigger_fn fn)
{
	struct event_trigger *t;
	bool found = false;

	igt_list_for_each_entry(t, &d->triggers, link) {
		if (type == t->type && fn == t->fn) {
			igt_list_del(&t->link);
			found = true;
			break;
		}
	}
	if (found) {
		igt_debug("removed trigger %p\n", t);
		free(t);
	} else {
		igt_debug("trigger of type %d was not removed as it's not in the list\n", type);
	}
}

/**
 * xe_eudebug_debugger_start_worker:
 * @d: pointer to the debugger
 *
 * Starts the debugger worker. Worker is resposible for reading all
 * incoming events from the debugger, put then into debugger log and
 * execute appropriate event triggers. Note that using the debuggers
 * event log while worker is running is not safe.
 */
void xe_eudebug_debugger_start_worker(struct xe_eudebug_debugger *d)
{
	int ret;

	ret = pthread_create(&d->worker_thread, NULL, &debugger_worker_loop, d);

	igt_assert_f(ret == 0, "Debugger worker thread creation failed!");
	d->worker_joinable = true;

	while(READ_ONCE(d->worker_state) != DEBUGGER_WORKER_RUNNING)
		;
}

/**
 * xe_eudebug_debugger_stop_worker:
 * @d: pointer to the debugger
 *
 * Stops the debugger worker. Event log is sorted by seqno after closure.
 */
void xe_eudebug_debugger_stop_worker(struct xe_eudebug_debugger *d)
{
	const int timeout_s = 3;
	struct timespec t = {};
	int ret = -1;

	/*
	 * A thread can be joined only once, and a worker that was never
	 * started has no thread to join: pthread_join() on either is
	 * undefined, and crashes on the zeroed pthread_t of the latter.
	 */
	if (!d->worker_joinable) {
		event_log_sort(d->log);
		return;
	}

	if (READ_ONCE(d->worker_state) == DEBUGGER_WORKER_RUNNING) {
		/* First time be polite. */
		WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_SHOULD_QUIT);
		igt_assert_eq(clock_gettime(CLOCK_REALTIME, &t), 0);
		t.tv_sec += timeout_s;

		ret = pthread_timedjoin_np(d->worker_thread, NULL, &t);
	}

	if (ret == ETIMEDOUT) {
		igt_info("DEBUGGER STATE %d FORCING\n", READ_ONCE(d->worker_state));
		WRITE_ONCE(d->worker_state, DEBUGGER_WORKER_FINISHED);
	}

	if (ret)
		pthread_join(d->worker_thread, NULL);
	d->worker_joinable = false;

	event_log_sort(d->log);
}

/**
 * xe_eudebug_debugger_signal_stage:
 * @d: pointer to the debugger
 * @stage: stage to signal
 *
 * Signals to client, waiting in xe_eudebug_client_wait_stage(),
 * releasing it to proceed.
 */
void xe_eudebug_debugger_signal_stage(struct xe_eudebug_debugger *d, uint64_t stage)
{
	token_signal(d->p_client, CLIENT_STAGE, stage);
}

/**
 * xe_eudebug_debugger_wait_stage:
 * @s: pointer to xe_eudebug_debugger structure
 * @stage: stage to wait on
 *
 * Pauses debugger until the client has signalled the corresponding stage with
 * xe_eudebug_client_signal_stage. This is only for situations where the actual
 * event flow is not enough to coordinate between client/debugger and extra sync
 * mechanism is needed.
 */
void xe_eudebug_debugger_wait_stage(struct xe_eudebug_session *s, uint64_t stage)
{
	u64 stage_in;

	igt_debug("debugger xe client fd: %d pausing for stage %" PRIu64 "\n", s->debugger->master_fd,
		  stage);

	stage_in = wait_from_client(s->client, DEBUGGER_STAGE);
	igt_debug("debugger xe client fd: %d stage %" PRIu64 ", expected %" PRIu64 ", stage\n",
		  s->debugger->master_fd, stage_in, stage);

	igt_assert_eq(stage_in, stage);
}

/**
 * xe_eudebug_debugger_kill:
 * @d: pointer to the debugger
 * @sig: signal to send
 *
 * Sends @sig signal to the debugger thread.
 * Passes the debugger struct to signal handler.
 */
void xe_eudebug_debugger_kill(struct xe_eudebug_debugger *d, int sig)
{
	igt_assert(d->worker_joinable);
	pthread_sigqueue(d->worker_thread, sig, (union sigval){ .sival_ptr = (void*)d });
}

/**
 * xe_eudebug_client_create_timeout:
 * @master_fd: xe client used to open the debugger connection
 * @work: function that opens xe device and executes arbitrary workload
 * @data: test's private data, allocated with MAP_SHARED | MAP_ANONYMOUS,
 * can be shared between client and debugger. Accessible via client->data.
 * Can be NULL.
 * @timeout: time period during which the client is expected to finish
 * its workload
 *
 *
 * Forks and creates the debugger process. @work won't be called until
 * xe_eudebug_client_start is called.
 *
 * Returns: newly created xe_eudebug_debugger structure with its
 * event log initialized.
 */
struct xe_eudebug_client *xe_eudebug_client_create_timeout(int master_fd, xe_eudebug_client_work_fn work,
							   void *data, int timeout_s)
{
	struct xe_eudebug_client *c;

	reap_leftovers();

	c = calloc(1, sizeof(*c));
	igt_assert(c);

	igt_assert(!pipe(c->p_in));
	igt_assert(!pipe(c->p_out));
	c->seqno = 1;
	c->log = xe_eudebug_event_log_create("client", MAX_EVENT_LOG_SIZE);
	c->done = 0;
	c->data = data;
	c->master_fd = master_fd;
	c->timeout_ms = timeout_s * MSEC_PER_SEC;
	c->allow_dead_client = false;
	pthread_mutex_init(&c->lock, NULL);

	igt_fork(child, 1) {
		int mypid;

		igt_assert_eq(c->pid, 0);

		/*
		 * A debugger worker that ran in the parent left its handlers
		 * installed. They are for signals queued to the worker, and
		 * the client must die on a plain SIGINT or SIGTERM instead.
		 */
		signal(SIGINT, SIG_DFL);
		signal(SIGTERM, SIG_DFL);

		close(c->p_out[0]);
		c->p_out[0] = -1;
		close(c->p_in[1]);
		c->p_in[1] = -1;

		/* XXX drm_open_driver dont allow skips from fork */
		c->fd = drm_open_driver(DRIVER_XE);
		igt_assert(c->fd > 0);

		xe_device_get(c->fd);

		mypid = getpid();
		client_signal(c, CLIENT_PID, mypid);
		client_signal(c, CLIENT_FD, c->fd);

		c->pid = client_wait_token(c, CLIENT_RUN);
		igt_assert_eq(c->pid, mypid);
		igt_assert(work);

		igt_debug("client: work start\n");
		work(c);
		igt_debug("client: work end\n");

		xe_device_put(c->fd);
		client_signal(c, CLIENT_FINI, c->seqno);

		event_log_write_to_fd(c->log, c->p_out[1]);

		c->pid = client_wait_token(c, CLIENT_STOP);
		igt_assert_eq(c->pid, mypid);
	}

	close(c->p_out[1]);
	c->p_out[1] = -1;
	close(c->p_in[0]);
	c->p_in[0] = -1;

	c->pid = wait_from_client(c, CLIENT_PID);
	c->fd = wait_from_client(c, CLIENT_FD);

	igt_info("client %d with running with pid %d\n", c->fd, c->pid);

	live_add(&c->live_link, &live_clients, &c->owner);

	return c;
}

/**
 * xe_eudebug_client_create:
 * @master_fd: xe client used to open the debugger connection
 * @work: function that opens xe device and executes arbitrary workload
 * @data: test's private data, allocated with MAP_SHARED | MAP_ANONYMOUS,
 * can be shared between client and debugger. Accessible via client->data.
 * Can be NULL.
 *
 * Calls xe_eudebug_client_create_timeout() with default timeout
 *
 * Returns: newly created xe_eudebug_debugger structure with its
 * event log initialized.
 */
struct xe_eudebug_client *xe_eudebug_client_create(int master_fd, xe_eudebug_client_work_fn work,
						   void *data)
{
	return xe_eudebug_client_create_timeout(master_fd, work, data, XE_EUDEBUG_DEFAULT_TIMEOUT_SEC);
}

/**
 * xe_eudebug_client_stop:
 * @c: pointer to xe_eudebug_client structure
 *
 * Waits for the end of client's work and exits the proccess.
 */
void xe_eudebug_client_stop(struct xe_eudebug_client *c)
{
	if (c->pid) {
		int waitstatus;
		int ret;

		xe_eudebug_client_wait_done(c);

		/*
		 * A killed client has no reader left on the pipe, and
		 * signalling it would raise SIGPIPE.
		 */
		ret = waitpid(c->pid, &waitstatus, WNOHANG);
		if (ret == 0) {
			token_signal(c->p_in, CLIENT_STOP, c->pid);
			ret = waitpid(c->pid, &waitstatus, 0);
		}

		/* process may be gone already */
		if (!(ret == -1 && errno == ECHILD))
			igt_assert_eq(ret, c->pid);

		c->pid = 0;
	}
}

/**
 * xe_eudebug_client_kill:
 * @c: pointer to xe_eudebug_client structure
 * @sig: signal to send
 *
 * Kills the client process with @sig and reaps it. The client is marked
 * done, so its event log is not read back.
 */
void xe_eudebug_client_kill(struct xe_eudebug_client *c, int sig)
{
	igt_assert(c->pid);

	WRITE_ONCE(c->done, 1);
	igt_assert_eq(kill(c->pid, sig), 0);
	igt_assert_eq(waitpid(c->pid, NULL, 0), c->pid);
}

/**
 * xe_eudebug_client_destroy:
 * @c: pointer to xe_eudebug_client structure to be freed
 *
 * Frees the @c client structure. Note that it calls xe_eudebug_client_stop if
 * client proccess has not terminated yet.
 */
void xe_eudebug_client_destroy(struct xe_eudebug_client *c)
{
	live_del(&c->live_link, c->owner);

	xe_eudebug_client_stop(c);
	pipe_close(c->p_in);
	pipe_close(c->p_out);
	xe_eudebug_event_log_destroy(c->log);
	pthread_mutex_destroy(&c->lock);
	free(c);
}

/**
 * xe_eudebug_client_get_seqno:
 * @c: pointer to xe_eudebug_client structure
 *
 * Increments and returns current seqno value of the given client @c
 *
 * Returns: incremented seqno
 */
uint64_t xe_eudebug_client_get_seqno(struct xe_eudebug_client *c)
{
	uint64_t ret;
	pthread_mutex_lock(&c->lock);
	ret = c->seqno++;
	pthread_mutex_unlock(&c->lock);
	return ret;
}

/**
 * xe_eudebug_client_start:
 * @c: pointer to xe_eudebug_client structure
 *
 * Starts execution of client's work function within the client's proccess.
 */
void xe_eudebug_client_start(struct xe_eudebug_client *c)
{
	token_signal(c->p_in, CLIENT_RUN, c->pid);
}

/**
 * xe_eudebug_client_wait_done:
 * @c: pointer to xe_eudebug_client structure
 *
 * Waits for the client work end updates the event log.
 * Doesn't terminate the client's proccess yet.
 */
void xe_eudebug_client_wait_done(struct xe_eudebug_client *c)
{
	if (c->done)
		return;
	c->seqno = wait_from_client(c, CLIENT_FINI);
	if (c->seqno != DEAD_CLIENT)
		xe_eudebug_client_read_log(c);
	c->done = 1;
}

/**
 * xe_eudebug_client_signal_stage:
 * @c: pointer to the client
 * @stage: stage to signal
 *
 * Signals to debugger, waiting in xe_eudebug_debugger_wait_stage(),
 * releasing it to proceed.
 */
void xe_eudebug_client_signal_stage(struct xe_eudebug_client *c, uint64_t stage)
{
	token_signal(c->p_out, DEBUGGER_STAGE, stage);
}

/**
 * xe_eudebug_client_wait_stage:
 * @c: pointer to xe_eudebug_client structure
 * @stage: stage to wait on
 *
 * Pauses client until the debugger has signalled the corresponding stage with
 * xe_eudebug_debugger_signal_stage. This is only for situations where the
 * actual event flow is not enough to coordinate between client/debugger and extra
 * sync mechanism is needed.
 *
 */
void xe_eudebug_client_wait_stage(struct xe_eudebug_client *c, uint64_t stage)
{
	u64 stage_in;

	if (c->done) {
		igt_warn("client: %d already done before %" PRIu64 "\n", c->pid, stage);
		return;
	}

	igt_debug("client: %d pausing for stage %" PRIu64 "\n", c->pid, stage);

	stage_in = client_wait_token(c, CLIENT_STAGE);
	igt_debug("client: %d stage %" PRIu64 ", expected %" PRIu64 ", stage\n", c->pid,
		  stage_in, stage);

	igt_assert_eq(stage_in, stage);
}

/**
 * xe_eudebug_session_create:
 * @fd: Xe file descriptor
 * @client_work: function passed to the xe_eudebug_client_create
 * @session_work: function to add extra session handling (if any)
 * @test_private: test's  data, allocated with MAP_SHARED | MAP_ANONYMOUS,
 * passed to client and debugger. Can be NULL.
 *
 * Creates session together with client and debugger structures.
 */
struct xe_eudebug_session *xe_eudebug_session_create(int fd,
						     xe_eudebug_client_work_fn client_work,
						     xe_eudebug_session_work_fn session_work,
						     void *test_private)
{
	struct xe_eudebug_session *s;

	s = calloc(1, sizeof(*s));
	igt_assert(s);

	s->client = xe_eudebug_client_create(fd, client_work, test_private);
	s->debugger = xe_eudebug_debugger_create(fd, test_private);
	s->priv = test_private;
	s->session_work = session_work;

	return s;
}

/**
 * xe_eudebug_session_start:
 * @s: pointer to xe_eudebug_session structure
 *
 * Attaches the debugger to the client, starts the debugger's async event
 * reader and starts the client. Pair with xe_eudebug_session_finish(), doing
 * whatever the test needs to do while the client runs in between.
 */
void xe_eudebug_session_start(struct xe_eudebug_session *s)
{
	igt_assert_eq(xe_eudebug_debugger_attach(s->debugger, s->client), 0);

	xe_eudebug_debugger_start_worker(s->debugger);

	xe_eudebug_client_start(s->client);
}

/**
 * xe_eudebug_session_finish:
 * @s: pointer to xe_eudebug_session structure
 *
 * Waits for the client started by xe_eudebug_session_start() to finish its
 * work, stops the debugger's event reader once it has drained the events and
 * stops the client.
 */
void xe_eudebug_session_finish(struct xe_eudebug_session *s)
{
	xe_eudebug_client_wait_done(s->client);

	xe_eudebug_debugger_stop_worker(s->debugger);

	xe_eudebug_client_stop(s->client);
}

/**
 * xe_eudebug_session_run:
 * @s: pointer to xe_eudebug_session structure
 *
 * Runs the session from xe_eudebug_session_start() to
 * xe_eudebug_session_finish(), doing the session work in between if a
 * callback was provided, and prints both event logs at debug level.
 */
void xe_eudebug_session_run(struct xe_eudebug_session *s)
{
	xe_eudebug_session_start(s);

	if (s->session_work)
		s->session_work(s);

	xe_eudebug_session_finish(s);

	xe_eudebug_event_log_print(s->debugger->log, true);
	xe_eudebug_event_log_print(s->client->log, true);
}

/**
 * xe_eudebug_session_check:
 * @s: pointer to xe_eudebug_session structure
 * @match_opposite: indicates whether check should match all
 * create and destroy events.
 * @filter: mask that represents events to be skipped during comparison, useful
 * for events like 'VM_BIND' since they can be asymmetric
 *
 * Validate debugger's log against the log created by the client.
 */
void xe_eudebug_session_check(struct xe_eudebug_session *s, bool match_opposite, uint32_t filter)
{
	xe_eudebug_event_log_compare(s->client->log, s->debugger->log, filter);

	if (match_opposite)
		xe_eudebug_event_log_match_opposite(s->debugger->log, filter);
}

/**
 * xe_eudebug_session_destroy:
 * @s: pointer to xe_eudebug_session structure
 *
 * Destroy session together with its debugger and client.
 */
void xe_eudebug_session_destroy(struct xe_eudebug_session *s)
{
	xe_eudebug_debugger_destroy(s->debugger);
	xe_eudebug_client_destroy(s->client);

	free(s);
}

#define to_base(x) ((struct prelim_drm_xe_eudebug_event *)&(x))

static void base_event(struct xe_eudebug_client *c,
		       struct prelim_drm_xe_eudebug_event *e,
		       uint32_t type,
		       uint32_t flags,
		       uint64_t size)
{
	e->type = type;
	e->flags = flags;
	e->seqno = xe_eudebug_client_get_seqno(c);
	e->len = size;
}

static void vm_event(struct xe_eudebug_client *c, uint32_t flags, uint32_t vm_id)
{
	struct prelim_drm_xe_eudebug_event_vm evm;

	base_event(c, to_base(evm), PRELIM_DRM_XE_EUDEBUG_EVENT_VM, flags, sizeof(evm));

	evm.vm_handle = vm_id;

	xe_eudebug_event_log_write(c->log, (void *)&evm);
}

static void exec_queue_event(struct xe_eudebug_client *c, uint32_t flags,
			     uint32_t vm_id,
			     uint32_t exec_queue_handle, uint16_t class,
			     uint16_t width)
{
	struct prelim_drm_xe_eudebug_event_exec_queue ee;

	base_event(c, to_base(ee), PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE,
		   flags, sizeof(ee));

	ee.vm_handle = vm_id;
	ee.exec_queue_handle = exec_queue_handle;
	ee.engine_class = class;
	ee.width = width;

	xe_eudebug_event_log_write(c->log, (void *)&ee);
}

#define EU_DEBUG_TOGGLE "device/prelim_enable_eudebug"

static char *get_card_name(int fd, char *card_name, size_t len)
{
	char sysfs_path[PATH_MAX];
	char link_target[PATH_MAX];
	char *card_start;
	ssize_t link_len;

	if (!igt_sysfs_path(fd, sysfs_path, sizeof(sysfs_path)))
		return NULL;

	link_len = readlink(sysfs_path, link_target, sizeof(link_target) - 1);
	if (link_len < 0)
		return NULL;

	link_target[link_len] = '\0';

	card_start = strstr(link_target, "card");
	if (!card_start)
		return NULL;

	snprintf(card_name, len, "%s", card_start);
	card_start = strchr(card_name, '/');
	if (card_start)
		*card_start = '\0';

	return card_name;
}

/**
 * __xe_eudebug_enable_getset
 * @fd: xe client
 * @old: pointer to store current toggle value
 * @new: pointer to new toggle value
 *
 * Stores current eudebug feature state in @old if not NULL. Sets new eudebug
 * feature state to @new if not NULL. Asserts if both @old and @new are NULL.
 *
 * Returns: 0 on success, -errno on failure.
 */
int __xe_eudebug_enable_getset(int fd, bool *old, bool *new)
{
	int ret = 0;
	int sysfs;
	bool val_before;
	struct stat st;

	igt_assert(new || old);
	igt_assert_eq(fstat(fd, &st), 0);

	sysfs = igt_sysfs_open(fd);
	if (sysfs < 0)
		return -errno;

	if (!__igt_sysfs_get_boolean(sysfs, EU_DEBUG_TOGGLE, &val_before)) {
		ret = -errno;
		goto out;
	}

	igt_debug("prelim_enable_eudebug before: %d\n", val_before);

	if (old)
		*old = val_before;

	if (new) {
		if (__igt_sysfs_set_boolean(sysfs, EU_DEBUG_TOGGLE, *new))
			igt_assert_eq(igt_sysfs_get_boolean(sysfs, EU_DEBUG_TOGGLE), *new);
		else
			ret = -errno;
	}

out:
	close(sysfs);

	return ret;
}

/**
 * xe_eudebug_print_version:
 *
 * Prints the IGT version and git sha this test was built from, as the
 * IGT-Version line at the start of the test run is not part of the
 * subtest output that CI keeps.
 */
void xe_eudebug_print_version(void)
{
	igt_info("IGT-Version: %s-%s\n", PACKAGE_VERSION, IGT_GIT_SHA1);
}

/**
 * xe_eudebug_enable
 * @fd: xe client
 * @enable: state toggle - true to enable, false to disable
 *
 * Enables/disables eudebug capability by writing to
 * '/sys/class/drm/card<N>/device/prelim_enable_eudebug' sysfs entry.
 *
 * Returns: previous toggle value, i.e. true when eudebugging was enabled,
 * false when eudebugging was disabled.
 */
bool xe_eudebug_enable(int fd, bool enable)
{
	char card_name[NAME_MAX];
	bool old = false;
	int ret = 0;

	/* When disabling eudebug, close all active debugger sessions first. */
	if (!enable)
		close_all_debugger_fds();

	/* 'struct drm_driver.postclose' runs asynchronously to 'close', wait for it to complete */
	for (int i = 0; i < 10; ++i) {
		ret = __xe_eudebug_enable_getset(fd, &old, &enable);

		if (ret != -EBUSY)
			break;

		if (i < 9) {
			igt_debug("xe_eudebug_enable: Failed (%d, %s), retrying...\n",
				  ret, strerror(-ret));
			sleep(1);
		}
	}

	if (ret == -ENOENT) {
		if (get_card_name(fd, card_name, sizeof(card_name)))
			igt_skip("'/sys/class/drm/%s/" EU_DEBUG_TOGGLE
				 "' sysfs attribute not found, EU DEBUG not supported\n",
				 card_name);
		else
			igt_skip("'" EU_DEBUG_TOGGLE
				 "' sysfs attribute not found, EU DEBUG not supported\n");
	}

	igt_abort_on_f(ret, "xe_eudebug_enable: Failed to %s eudebug (%d, %s)\n",
		       enable ? "enable" : "disable", ret, strerror(-ret));

	return old;
}

/**
 * xe_eudebug_client_vm_create:
 * @c: pointer to xe_eudebug_client structure
 * @flags: vm bind flags
 * @ext: pointer to the first user extension
 *
 * Calls xe_vm_create() and logs corresponding events
 *
 * Returns: valid vm handle
 */
uint32_t xe_eudebug_client_vm_create(struct xe_eudebug_client *c,
				     uint32_t flags, uint64_t ext)
{
	uint32_t vm;

	igt_assert(c);
	vm = xe_vm_create(c->fd, flags, ext);
	vm_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE, vm);

	return vm;
}

/**
 * xe_eudebug_client_vm_destroy:
 * @c: pointer to xe_eudebug_client structure
 * vm: vm handle
 *
 * Calls xe_vm_destroy() and logs the corresponding event in
 * client's event log.
 */
void xe_eudebug_client_vm_destroy(struct xe_eudebug_client *c, uint32_t vm)
{
	igt_assert(c);
	xe_vm_destroy(c->fd, vm);
	vm_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY, vm);
}

/**
 * xe_eudebug_client_exec_queue_create:
 * @c: pointer to xe_eudebug_client structure
 * @create: exec_queue create drm struct
 *
 * Calls xe exec queue create ioctl and logs the corresponding event in
 * client's event log.
 *
 * Returns: valid exec queue handle
 */
uint32_t xe_eudebug_client_exec_queue_create(struct xe_eudebug_client *c,
					     struct drm_xe_exec_queue_create *create)
{
	struct drm_xe_engine_class_instance *instances;
	struct drm_xe_ext_set_property *ext;
	bool send = false;
	uint16_t class;

	igt_assert(c);
	igt_assert(create);

	instances = from_user_pointer(create->instances);
	class = instances[0].engine_class;

	igt_assert_eq(igt_ioctl(c->fd, DRM_IOCTL_XE_EXEC_QUEUE_CREATE, create), 0);

	for (ext = from_user_pointer(create->extensions); ext;
	     ext = from_user_pointer(ext->base.next_extension))
		if (ext->base.name == DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY &&
		    ext->property == PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG &&
		    ext->value & PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE)
			send = true;

	if (send) {
		exec_queue_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE, create->vm_id,
				 create->exec_queue_id, class, create->width);
	}

	return create->exec_queue_id;
}

/**
 * xe_eudebug_client_exec_queue_destroy:
 * @c: pointer to xe_eudebug_client structure
 * @create: exec_queue create drm struct which was used for creation
 *
 * Calls xe exec_queue destroy ioctl and logs the corresponding event in
 * client's event log.
 */
void xe_eudebug_client_exec_queue_destroy(struct xe_eudebug_client *c,
					  struct drm_xe_exec_queue_create *create)
{
	struct drm_xe_engine_class_instance *instances;
	struct drm_xe_exec_queue_destroy destroy = {};
	struct drm_xe_ext_set_property *ext;
	bool send = false;
	uint16_t class;

	igt_assert(c);
	igt_assert(create);

	destroy.exec_queue_id = create->exec_queue_id;
	instances = from_user_pointer(create->instances);
	class = instances[0].engine_class;

	for (ext = from_user_pointer(create->extensions); ext;
	     ext = from_user_pointer(ext->base.next_extension))
		if (ext->base.name == DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY &&
		    ext->property == PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG &&
		    ext->value & PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE)
			send = true;

	if (send)
		exec_queue_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY, create->vm_id,
				 create->exec_queue_id, class, create->width);

	igt_assert_eq(igt_ioctl(c->fd, DRM_IOCTL_XE_EXEC_QUEUE_DESTROY, &destroy), 0);
}

/**
 * xe_eudebug_client_vm_bind_event:
 * @c: pointer to xe_eudebug_client structure
 * @event_flags: base event flags
 * @vm: vm handle
 * @bind_flags: bind flags of vm_bind_event
 * @num_binds_ops: number of bind (operations) for event
 * @ref_seqno: base vm bind reference seqno
 * Logs vm bind event in client's event log.
 */
void xe_eudebug_client_vm_bind_event(struct xe_eudebug_client *c,
				     uint32_t event_flags,
				     uint32_t vm, uint32_t bind_flags,
				     uint32_t num_bind_ops, u64 *ref_seqno)
{
	struct prelim_drm_xe_eudebug_event_vm_bind evmb;

	igt_assert(c);
	igt_assert(ref_seqno);

	base_event(c, to_base(evmb), PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND,
		   event_flags, sizeof(evmb));
	evmb.vm_handle = vm;
	evmb.flags = bind_flags;
	evmb.num_bind_ops = num_bind_ops;

	*ref_seqno = evmb.base.seqno;

	xe_eudebug_event_log_write(c->log, (void *)&evmb);
}

/**
 * xe_eudebug_client_vm_bind_op_event:
 * @c: pointer to xe_eudebug_client structure
 * @event_flags: base event flags
 * @bind_ref_seqno: base vm bind reference seqno
 * @op_ref_seqno: output, the vm_bind_op event seqno
 * @addr: ppgtt address
 * @size: size of the binding
 *
 * Logs vm bind op event in client's event log.
 */
void xe_eudebug_client_vm_bind_op_event(struct xe_eudebug_client *c, uint32_t event_flags,
					uint64_t bind_ref_seqno, uint64_t *op_ref_seqno,
					uint64_t addr, uint64_t range)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data op = { 0 };

	igt_assert(c);
	igt_assert(op_ref_seqno);

	base_event(c, to_base(op), PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA,
		   event_flags, sizeof(op));
	op.vm_bind_ref_seqno = bind_ref_seqno;
	op.addr = addr;
	op.range = range;

	*op_ref_seqno = op.base.seqno;

	xe_eudebug_event_log_write(c->log, (void *)&op);
}

/**
 * xe_eudebug_client_vm_bind_ufence_event:
 * @c: pointer to xe_eudebug_client structure
 * @event_flags: base event flags
 * @ref_seqno: base vm bind event seqno
 *
 * Logs vm bind ufence event in client's event log.
 */
void xe_eudebug_client_vm_bind_ufence_event(struct xe_eudebug_client *c, uint32_t event_flags,
					    uint64_t ref_seqno)
{
	struct prelim_drm_xe_eudebug_event_vm_bind_ufence f;

	igt_assert(c);

	base_event(c, to_base(f), PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE,
		   event_flags, sizeof(f));
	f.vm_bind_ref_seqno = ref_seqno;

	xe_eudebug_event_log_write(c->log, (void *)&f);
}

static bool has_user_fence(const struct drm_xe_sync *sync, uint32_t num_syncs)
{
	while (num_syncs--)
		if (sync[num_syncs].type == DRM_XE_SYNC_TYPE_USER_FENCE)
			return true;

	return false;
}

static int  __xe_eudebug_client_vm_bind(struct xe_eudebug_client *c,
					uint32_t vm, uint32_t exec_queue,
					uint32_t bo, uint64_t offset,
					uint64_t addr, uint64_t size,
					uint32_t op, uint32_t flags,
					struct drm_xe_sync *sync,
					uint32_t num_syncs,
					uint32_t prefetch_region,
					uint8_t pat_index, uint64_t op_ext)
{
	const bool ufence = has_user_fence(sync, num_syncs);
	const uint32_t bind_flags = ufence ? PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE : 0;
	uint64_t seqno = 0, op_seqno = 0;
	uint32_t bind_base_flags = 0;
	struct prelim_drm_xe_vm_bind_op_ext_debug_data *ext;
	int ret;

	switch (op) {
	case PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA:
		bind_base_flags = PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE;
		break;
	case PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA:
		bind_base_flags = PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY;
		igt_assert_eq(ufence, false);
		break;
	default:
		/* Wrapper used for VM_BIND_OP that we are not tracking */
		break;
	}

	ret = ___xe_vm_bind(c->fd, vm, exec_queue, bo, offset, addr, size,
			    op, flags, sync, num_syncs, prefetch_region,
			    pat_index, 0, op_ext);

	if (ret)
		return ret;

	if (!bind_base_flags)
		return 0; /* No events to log */

	igt_assert(op_ext);

	ext = from_user_pointer(op_ext);
	xe_eudebug_client_vm_bind_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE,
					vm, bind_flags, 1, &seqno);
	xe_eudebug_client_vm_bind_op_event(c, bind_base_flags,
					   seqno, &op_seqno, ext->addr, ext->range);

	if (ufence)
		xe_eudebug_client_vm_bind_ufence_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE |
						       PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK,
						       seqno);
	return ret;
}

static void _xe_eudebug_client_vm_bind(struct xe_eudebug_client *c,
				       uint32_t vm, uint32_t bo,
				       uint64_t offset, uint64_t addr, uint64_t size,
				       uint32_t op,
				       uint32_t flags,
				       struct drm_xe_sync *sync,
				       uint32_t num_syncs,
				       uint64_t op_ext)
{
	const uint32_t exec_queue_id = 0;
	const uint32_t prefetch_region = 0;

	igt_assert_eq(__xe_eudebug_client_vm_bind(c, vm, exec_queue_id, bo, offset,
						  addr, size, op, flags,
						  sync, num_syncs, prefetch_region,
						  DEFAULT_PAT_INDEX, op_ext),
		      0);
}

/**
 * xe_eudebug_client_vm_bind_debug_data_add
 * @c: pointer to xe_eudebug_client structure
 * @vm: vm handle
 * @offset: offset into the debug data file
 * @addr: ppgtt address
 * @range: size of the binding
 * @pseudopath: pseudopath of the metadata
 * @path: path of the metadata file
 * @sync: sync objects
 * @num_syncs: number of sync objects
 *
 * Calls xe vm_bind ioctl and logs the corresponding event in client's event log.
 */
void xe_eudebug_client_vm_bind_debug_data_add(struct xe_eudebug_client *c, uint32_t vm,
					      uint32_t offset, uint64_t addr, uint64_t range,
					      uint64_t pseudopath, char *path,
					      struct drm_xe_sync *sync, uint32_t num_syncs)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = { 0, };

	igt_assert(!pseudopath || !path);

	op_ext.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
	op_ext.base.next_extension = 0;
	op_ext.base.pad = 0;

	if (path) {
		strncpy(op_ext.pathname, path, PATH_MAX - 1);
		op_ext.flags = 0;
	} else {
		op_ext.pseudopath = pseudopath;
		op_ext.flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;
	}

	op_ext.addr = addr;
	op_ext.range = range;
	op_ext.offset = offset;

	_xe_eudebug_client_vm_bind(c, vm, 0, 0, 0, 0,
				   PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA, 0,
				   sync, num_syncs, to_user_pointer(&op_ext));
}

/**
 * xe_eudebug_client_vm_bind_debug_data_remove
 * @c: pointer to xe_eudebug_client structure
 * @vm: vm handle
 * @addr: ppgtt address
 * @range: size of the binding
 *
 * Calls xe vm_bind ioctl and logs the corresponding event in client's event log.
 */
void xe_eudebug_client_vm_bind_debug_data_remove(struct xe_eudebug_client *c, uint32_t vm,
						 uint64_t addr, uint64_t range)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = { 0, };

	op_ext.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
	op_ext.base.next_extension = 0;
	op_ext.base.pad = 0;

	op_ext.addr = addr;
	op_ext.range = range;

	_xe_eudebug_client_vm_bind(c, vm, 0, 0, 0, 0,
				   PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA, 0,
				   NULL, 0, to_user_pointer(&op_ext));
}

/**
 * xe_eudebug_client_vm_bind_array
 * @c: pointer to xe_eudebug_client structure
 * @vm: vm handle
 * @exec_queue: exec queue handle
 * @bind_ops: array of vm bind operations
 * @num_binds: number of bind operations
 * @sync: sync objects
 * @num_syncs: number of sync objects
 *
 * Wrapper for xe vm_bind_array ioctl. Logs the relevant events (EVENT_VM_BIND,
 * EVENT_VM_BIND_OP_DEBUG_DATA if debug data ops are present and EVENT_VM_BIND_UFENCE if debug data
 * ops are present and ufence is provided) in client's event log.
 */
void xe_eudebug_client_vm_bind_array(struct xe_eudebug_client *c,
				     uint32_t vm, uint32_t exec_queue,
				     struct drm_xe_vm_bind_op *bind_ops,
				     uint32_t num_binds, struct drm_xe_sync *sync,
				     uint32_t num_syncs)
{
	uint64_t bind_seqno = 0, bind_op_seqno = 0;
	bool ufence = has_user_fence(sync, num_syncs);
	uint32_t event_flags = 0;
	int dd_binds = 0;

	xe_vm_bind_array(c->fd, vm, 0, bind_ops, num_binds, sync, num_syncs);

	for (int i = 0; i < num_binds; i++)
		if (bind_ops[i].op == PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA ||
		    bind_ops[i].op == PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA)
			dd_binds++;

	if (!dd_binds)
		return; /* No debug data ops, no events to log */

	xe_eudebug_client_vm_bind_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE,
					vm, ufence ? PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE : 0,
					dd_binds, &bind_seqno);

	for (int i = 0; i < num_binds; i++) {
		struct prelim_drm_xe_vm_bind_op_ext_debug_data *ext_dd = NULL;
		struct drm_xe_user_extension *ext = NULL;
		int ext_count = 0;

		if (bind_ops[i].op != PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA &&
		    bind_ops[i].op != PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA)
		    continue;

		ext = from_user_pointer(bind_ops[i].extensions);
		while (ext) {
			if (ext->name == PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA)
				ext_dd = igt_container_of(ext, ext_dd, base);
			ext_count++;
			ext = from_user_pointer(ext->next_extension);
		}

		igt_assert(ext_dd);
		event_flags = (bind_ops[i].op == PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA) ?
			      PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE : PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY;
		xe_eudebug_client_vm_bind_op_event(c, event_flags,
						   bind_seqno,
						   &bind_op_seqno,
						   ext_dd->addr,
						   ext_dd->range);
	}

	if (ufence)
		xe_eudebug_client_vm_bind_ufence_event(c, PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE |
						       PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK,
						       bind_seqno);
}

/**
 * xe_eudebug_client_vm_bind_map_with_debug_data
 * @c: pointer to xe_eudebug_client structure
 * @vm: vm handle
 * @addr: ppgtt address to map to
 * @range: size of the binding
 * @bo: buffer object handle
 * @bo_offset: offset within the buffer object
 * @path: path of the metadata file
 * @pseudopath: pseudopath of the metadata
 * @offset: offset into the debug data file
 * @sync: sync objects
 * @num_syncs: number of sync objects
 *
 * Calls xe vm_bind_array ioctl with two ops: OP_MAP and OP_ADD_DEBUG_DATA. Logs the corresponding
 * events (EVENT_VM_BIND, EVENT_VM_BIND_OP_DEBUG_DATA and if ufence provided, EVENT_VM_BIND_UFENCE)
 * in client's event log.
 */
void xe_eudebug_client_vm_bind_map_with_debug_data(struct xe_eudebug_client *c, uint32_t vm,
						   uint64_t addr, uint64_t range,
						   uint32_t bo, uint64_t bo_offset,
						   char *path, uint64_t pseudopath, uint32_t offset,
						   struct drm_xe_sync *sync, uint32_t num_syncs)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = { 0, };
	struct drm_xe_vm_bind_op *bind_ops, *op;
	const int bind_cnt = 2;

	igt_assert(!path || !pseudopath);

	bind_ops = calloc(bind_cnt, sizeof(*bind_ops));

	/* prepare map op */
	op = &bind_ops[0];
	op->extensions = 0;
	op->obj = bo;
	op->obj_offset = bo_offset;
	op->range = range;
	op->addr = addr;
	op->op = DRM_XE_VM_BIND_OP_MAP;
	op->flags = 0;
	op->prefetch_mem_region_instance = 0;
	op->pat_index = intel_get_pat_idx_wb(c->fd);

	/* prepare debug data op */
	op_ext.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
	op_ext.base.next_extension = 0;
	op_ext.base.pad = 0;

	if (path) {
		strncpy(op_ext.pathname, path, PATH_MAX - 1);
		op_ext.flags = 0;
	} else {
		op_ext.pseudopath = pseudopath;
		op_ext.flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;
	}

	op_ext.addr = addr;
	op_ext.range = range;
	op_ext.offset = offset;

	op = &bind_ops[1];
	op->extensions = to_user_pointer(&op_ext);
	op->obj = 0;
	op->obj_offset = 0;
	op->range = 0;
	op->addr = 0;
	op->op = PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA;
	op->flags = 0;
	op->prefetch_mem_region_instance = 0;
	/* annotates a range, maps nothing: pat_index ignored */
	op->pat_index = 0;

	xe_eudebug_client_vm_bind_array(c, vm, 0, bind_ops, 2, sync, num_syncs);
}

/**
 * xe_eudebug_client_vm_bind_unmap_with_debug_data
 * @c: pointer to xe_eudebug_client structure
 * @vm: vm handle
 * @addr: ppgtt address to unmap
 * @range: size of the binding
 *
 * Calls xe vm_bind_array ioctl with two ops: OP_UNMAP and OP_REMOVE_DEBUG_DATA. Logs
 * the corresponding events (EVENT_VM_BIND and EVENT_VM_BIND_OP_DEBUG_DATA) in client's event log.
 */
void xe_eudebug_client_vm_bind_unmap_with_debug_data(struct xe_eudebug_client *c, uint32_t vm,
						     uint64_t addr, uint64_t range)
{
	struct prelim_drm_xe_vm_bind_op_ext_debug_data op_ext = { 0, };
	struct drm_xe_vm_bind_op *bind_ops, *op;
	const int bind_cnt = 2;

	bind_ops = calloc(bind_cnt, sizeof(*bind_ops));

	/* prepare unmap op */
	op = &bind_ops[0];
	op->extensions = 0;
	op->range = range;
	op->addr = addr;
	op->op = DRM_XE_VM_BIND_OP_UNMAP;
	op->flags = 0;
	op->prefetch_mem_region_instance = 0;
	op->pat_index = intel_get_pat_idx_wb(c->fd);

	/* prepare debug data op */
	op_ext.base.name = PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
	op_ext.base.next_extension = 0;
	op_ext.base.pad = 0;

	op_ext.addr = addr;
	op_ext.range = range;

	op = &bind_ops[1];
	op->extensions = to_user_pointer(&op_ext),
		op->obj = 0,
		op->obj_offset = 0,
		op->range = 0,
		op->addr = 0,
		op->op = PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA,
		op->flags = 0,
		op->prefetch_mem_region_instance = 0,
		/* annotates a range, maps nothing: pat_index ignored */
		op->pat_index = 0;

	xe_eudebug_client_vm_bind_array(c, vm, 0, bind_ops, 2, NULL, 0);
}

void xe_eudebug_ack_ufence(int debugfd,
			   const struct prelim_drm_xe_eudebug_event_vm_bind_ufence *f)
{
	struct prelim_drm_xe_eudebug_ack ack = { 0, };
	char event_str[XE_EUDEBUG_EVENT_STRING_MAX_LEN];

	igt_assert(f);

	ack.seqno = f->base.seqno;

	xe_eudebug_event_to_str((void *)f, event_str, XE_EUDEBUG_EVENT_STRING_MAX_LEN);
	igt_debug("delivering ack for event: %s\n", event_str);
	igt_assert_eq(igt_ioctl(debugfd, PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT, &ack), 0);
}

/**
 * xe_eudebug_ack_ufence_trigger:
 * @d: pointer to the debugger
 * @e: vm bind ufence event
 *
 * Debugger trigger for PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE that acks every
 * ufence as it is created, for tests that need the client binds to make
 * progress but don't care about holding them.
 */
void xe_eudebug_ack_ufence_trigger(struct xe_eudebug_debugger *d,
				   struct prelim_drm_xe_eudebug_event *e)
{
	if (e->flags & PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE)
		xe_eudebug_ack_ufence(d->fd, (void *)e);
}
