/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2023 Intel Corporation
 */

#ifndef _XE_DRM_PRELIM_H_
#define _XE_DRM_PRELIM_H_

#include <linux/limits.h>

#include "xe_drm.h"

/*
 * Internal/downstream declarations must be added here, not to
 * xe_drm.h. The values in xe_drm_prelim.h must also be kept
 * synchronized with values in xe_drm.h.
 */

/*
 * Default marker for PRELIM values in shared flags/extensions
 */
#define PRELIM_DRM_XE_VALUE_INDICATOR		(1 << 16)

/*
 * Default mask for PRELIM values created by PRELIM_DRM_XE_VALUE_INDICATOR.
 * The PRELIM value shall be created by:
 * PRELIM_DRM_XE_VALUE_INDICATOR | value
 * and 'value' shall be smaller than MASK value.
 */
#define PRELIM_DRM_XE_VALUE_MASK		0xffff

/*
 * Value of the PRELIM flag/extension without PRELIM INDICATOR
 */
#define PRELIM_DRM_XE_VALUE(val)		((val) & PRELIM_DRM_XE_VALUE_MASK)

#define PRELIM_V2_DRM_XE_EUDEBUG_CONNECT		0x58 /* PRELIM_DRM_XE_EUDEBUG_CONNECT was 0x59 - dropped. */

#define PRELIM_DRM_XE_MAMQ_HANDLE_TO_FD        0x55
#define PRELIM_DRM_XE_MAMQ_FD_TO_HANDLE        0x54


#define PRELIM_DRM_IOCTL_XE_MAMQ_HANDLE_TO_FD \
                DRM_IOWR(DRM_COMMAND_BASE + PRELIM_DRM_XE_MAMQ_HANDLE_TO_FD, struct prelim_drm_xe_mamq_handle)
#define PRELIM_DRM_IOCTL_XE_MAMQ_FD_TO_HANDLE \
                DRM_IOWR(DRM_COMMAND_BASE + PRELIM_DRM_XE_MAMQ_FD_TO_HANDLE, struct prelim_drm_xe_mamq_handle)

#define PRELIM_DRM_XE_DEVICE_QUERY_OA_UNITS		(PRELIM_DRM_XE_VALUE_INDICATOR | 7)
#define PRELIM_DRM_XE_DEVICE_QUERY_HWTRACE_TIMESTAMP	(PRELIM_DRM_XE_VALUE_INDICATOR | 8)
#define PRELIM_DRM_XE_DEVICE_QUERY_SCALE		(PRELIM_DRM_XE_VALUE_INDICATOR | 9)
#define PRELIM_DRM_XE_DEVICE_QUERY_GPU_CAP_LIST	(PRELIM_DRM_XE_VALUE_INDICATOR | 10)
#define PRELIM_DRM_XE_DEVICE_QUERY_HWTRACE_FABRIC	(PRELIM_DRM_XE_VALUE_INDICATOR | 11)

/* Internal DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY properties */
/*
 * Keep the multi-queue group active after the primary queue is destroyed.
 * Only supported in MAMQ mode.
 */
#define     PRELIM_DRM_XE_MULTI_GROUP_KEEP_ACTIVE			(1ull << 62)
/* The group is Multi Address Multi Queue (MAMQ) */
#define     PRELIM_DRM_XE_MULTI_GROUP_MAMQ				(1ull << 61)
#define   PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_SUPER_GROUP             0x22
/* Create a new super group with this queue as root queue */
#define     PRELIM_DRM_XE_SUPER_GROUP_CREATE				(1ull << 63)

/**
 * struct prelim_drm_xe_mamq_handle - Multi-queue group export/import handle
 */
struct prelim_drm_xe_mamq_handle {
	/** @exec_queue_id: Exec queue ID */
	__u32 exec_queue_id;

	/** @fd: Returned multi-queue group FD */
	__s32 fd;

	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * enum prelim_drm_xe_observation_type - Observation stream types
 */
enum prelim_drm_xe_observation_type {
	/** @PRELIM_DRM_XE_OBSERVATION_TYPE_HWTRACE: hwtrace sampling observation stream type */
	PRELIM_DRM_XE_OBSERVATION_TYPE_HWTRACE = 129,
};

/* BEGIN: EU debug, in sync with the KMD include/uapi/drm/xe_drm_prelim.h */


#define PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT \
	DRM_IOW(DRM_COMMAND_BASE + PRELIM_V2_DRM_XE_EUDEBUG_CONNECT, struct prelim_v2_drm_xe_eudebug_connect)

/**
 * struct prelim_drm_xe_vm_bind_op_ext_debug_data - debug data extension struct for
 * :c:type:`drm_xe_vm_bind_op`
 *
 * The GPU VM can be annotated by issuing a bind operation with the
 * :c:member:`drm_xe_vm_bind_op.op` set to %PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA or
 * %PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA. Each such operation has to provide a
 * :c:type:`prelim_drm_xe_vm_bind_op_ext_debug_data` extension, which describes the
 * debug data to add or remove.
 *
 * This extension can either point to a file that contains relevant debug data
 * or annotate the VM range with a pseudopath by setting the
 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO flag and providing one of the supported
 * pseudopath values:
 *
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA
 *
 * The extension is chained through :c:member:`drm_xe_vm_bind_op.extensions`
 * with the name %PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA. It is required by,
 * and only valid for, the two debug data operations; any other extension, or
 * the extension on another operation, is rejected. The
 * :c:member:`drm_xe_vm_bind_op.pat_index` is ignored for these operations as
 * they annotate a range rather than map anything, so zero is fine.
 *
 * Debug data operations take effect as the ioctl processes them, they are not
 * ordered against earlier work on the bind exec queue. A
 * &DRM_IOCTL_XE_VM_BIND carrying a debug data operation therefore does not
 * support in-fences: any &struct drm_xe_sync without %DRM_XE_SYNC_FLAG_SIGNAL
 * fails the ioctl with -EOPNOTSUPP.
 */
struct prelim_drm_xe_vm_bind_op_ext_debug_data {
	/** @base: Base user extension */
	struct drm_xe_user_extension base;

	/** @addr: Address of the debug data mapping */
	__u64 addr;

	/** @range: Range of the debug data mapping */
	__u64 range;

#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO (1 << 0)
	/** @flags: Debug data flags */
	__u64 flags;

	/**
	 * @offset: Offset into the debug data file, MBZ when
	 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set
	 */
	__u64 offset;

	/** @reserved: Reserved */
	__u64 reserved;

	union {
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA	0x1
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA	0x2
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA	0x3
		/**
		 * @pseudopath: Pseudopath used when
		 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set, the rest
		 * of the union MBZ then
		 */
		__u64 pseudopath;

		/**
		 * @pathname: Path to the debug data file, NUL terminated and
		 * not empty
		 */
		char pathname[PATH_MAX];
	};
};

#define PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA	(PRELIM_DRM_XE_VALUE_INDICATOR | 0x1)

/* Values of drm_xe_vm_bind_op.op */
#define PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA		(PRELIM_DRM_XE_VALUE_INDICATOR | 0x0)
#define PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA	(PRELIM_DRM_XE_VALUE_INDICATOR | 0x1)

/*
 * PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG - Make the queue debuggable
 * by an EU debugger. The queue runs in runalone mode (up to Xe3), one engine
 * at a time, with a preemption timeout of 0. Fails with -EINVAL unless the
 * value is exactly PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE and the queue
 * is a width 1 render or compute queue on a VM created with
 * DRM_XE_VM_CREATE_FLAG_FAULT_MODE, not combined with
 * DRM_XE_EXEC_QUEUE_SET_PROPERTY_PXP_TYPE or
 * DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_GROUP. Fails with -EOPNOTSUPP if the
 * kernel is built without CONFIG_PRELIM_DRM_XE_EUDEBUG or the GuC does not
 * support debug contexts, and with -EPERM if eudebug is not enabled through
 * sysfs.
 * PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE makes an unhandled
 * pagefault raise an EU exception reported to the debugger, instead of a
 * catastrophic error and engine reset. Fails with -EOPNOTSUPP before Xe3p.
 */
#define   PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG		(PRELIM_DRM_XE_VALUE_INDICATOR | 0x0)
#define     PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE		(1 << 0)
#define     PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE	(1 << 1)

/**
 * struct prelim_v2_drm_xe_eudebug_connect - Input of &PRELIM_DRM_IOCTL_XE_EUDEBUG_CONNECT
 *
 * This structure is used to connect to an eudebug interface of target drm file.
 *
 * On connect, the resources the target already has are first relayed to
 * the debugger as events. This is called discovery. The events are
 * queued before the ioctl returns. If they do not fit the event queue,
 * the ioctl fails with -ENOSPC.
 *
 * The ioctl waits for the target's resource ioctls in flight to finish,
 * and fails with -EINTR if a fatal signal arrives meanwhile.
 */
struct prelim_v2_drm_xe_eudebug_connect {
	/** @extensions: Pointer to the first extension struct, if any */
	__u64 extensions;

	/** @fd: Debug target DRM client fd */
	__u64 fd;

	/** @flags: Flags, MBZ */
	__u64 flags;

	/** @reserved: MBZ */
	__u64 reserved;
};

/**
 * DOC: PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT
 *
 * Receive one event from the connection returned by
 * &PRELIM_DRM_IOCTL_XE_EUDEBUG_CONNECT. The argument is a pointer to a
 * &struct prelim_drm_xe_eudebug_event filled in as described there.
 *
 * A connection starts out blocking, and then waits up to five seconds for
 * an event to arrive; O_NONBLOCK can be set on it with fcntl(). Only one
 * reader at a time is allowed on a connection.
 *
 * Return: 0 on success. Negative error code on failure:
 *
 * - -EMSGSIZE if the pending event is larger than the supplied len. len is
 *   updated with the size needed and the event stays queued.
 * - -ETIMEDOUT if the blocking wait expired with no event.
 * - -EAGAIN if O_NONBLOCK was set and no event was queued.
 * - -EBUSY if another thread is already reading on this connection.
 * - -ENOTCONN if the debug target is gone.
 *
 * Detaching discards whatever is still queued: the events describe resources
 * of a client that no longer exists, and the handles in them can no longer be
 * resolved. A debugger that gets -ENOTCONN, or EPOLLHUP from poll(), should
 * treat the event stream as having ended at an unspecified point rather than
 * assume it saw everything the target did.
 */
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT		_IOWR('j', 0x0, struct prelim_drm_xe_eudebug_event)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT		_IOW('j', 0x4, struct prelim_drm_xe_eudebug_ack)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN		_IOW('j', 0x1, struct prelim_drm_xe_eudebug_vm_open)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL		_IOWR('j', 0x2, struct prelim_drm_xe_eudebug_eu_control)

/**
 * struct prelim_drm_xe_eudebug_event - Base type of event delivered by xe_eudebug.
 *
 * Base event for xe_eudebug interface.
 *
 * For receiving events :c:member:`prelim_drm_xe_eudebug_event.type` has to
 * be PRELIM_DRM_XE_EUDEBUG_EVENT_READ. On return, this is set to the type
 * of event received. :c:member:`prelim_drm_xe_eudebug_event.len` has to be
 * set to maximum size that can be received. On return, len will be set
 * to the event size. If the pending event was larger than this size,
 * -EMSGSIZE is returned instead of 0 and the caller should retry with a larger
 * allocated receive length.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.seqno` can be used to form a timeline
 * as event delivery order does not guarantee event creation
 * order. Must be zero in the read request.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.flags` will indicate if a resource was
 * created, destroyed, or if its state changed. Must be zero in the read
 * request.
 *
 * If PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK is set, xe_eudebug
 * will hold the said resource until it is acked by userspace
 * using the acking ioctl with the seqno of the said event.
 *
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_NONE and %PRELIM_DRM_XE_EUDEBUG_EVENT_READ are never
 * delivered: the first is unused and the second is the request type for
 * the read ioctl.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.len` is authoritative for the event that
 * was read, and events may grow fields in later kernels. Step to the next
 * event and skip a type this debugger does not know by @len rather than by
 * the size of the matching struct in the header it was built against.
 */
struct prelim_drm_xe_eudebug_event {
	/** @len: Length */
	__u32 len;

	/** @type: Type */
	__u16 type;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_NONE		0
#define PRELIM_DRM_XE_EUDEBUG_EVENT_READ		1
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM			3
#define PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE		4
#define PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION	5
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND		6
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE	8
/* 11 is reserved for PRELIM_DRM_XE_EUDEBUG_EVENT_PAGEFAULT */
#define PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST		12
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA	14

	/** @flags: Flags */
	__u16 flags;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE		(1 << 0)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY		(1 << 1)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE	(1 << 2)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK		(1 << 3)

	/**
	 * @seqno: Sequence number, for the debugger to construct a timeline.
	 *
	 * Allocated per connection and monotonically increasing, taken at the
	 * point the event is generated rather than when it is queued.
	 *
	 * Event generation is asynchronous: threads in the target produce
	 * events concurrently, so events are not guaranteed to arrive in
	 * seqno order. The numbering may also contain gaps, as a number can
	 * be allocated for an event that is never queued. Neither a lower
	 * seqno arriving after a higher one nor a gap means an event was
	 * lost; if an event cannot be queued the connection is disconnected
	 * instead of silently dropping it.
	 *
	 * Use this to order and correlate the events that have been read,
	 * which is what timeline means here, and to refer back to an earlier
	 * event: %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE and
	 * &prelim_drm_xe_eudebug_ack.seqno identify the event they belong to this
	 * way. Do not use it as a delivery order guarantee.
	 */
	__u64 seqno;

	/** @reserved: Reserved field, must be zero. */
	__u64 reserved;
};

/**
 * struct prelim_drm_xe_eudebug_event_vm - VM event
 *
 * VM event is delivered when vm is created or destroyed. Only vms created
 * with %DRM_XE_VM_CREATE_FLAG_FAULT_MODE, the ones debuggable exec queues
 * can run on, are reported; other vms of the target are not visible to the
 * debugger.
 */
struct prelim_drm_xe_eudebug_event_vm {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_handle: unique handle for vm */
	__u64 vm_handle;
};

/**
 * struct prelim_drm_xe_eudebug_event_exec_queue - Exec Queue resource event
 *
 * Resource creation/destruction event for an Exec Queue. Only queues
 * created with %PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG are reported.
 */
struct prelim_drm_xe_eudebug_event_exec_queue {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/**
	 * @vm_handle: the vm handle this exec queue belongs to, or 0 if the
	 * vm was destroyed before this event. A vm can be destroyed while
	 * its exec queues live on, so a destroy event can carry 0 where the
	 * create event carried the vm handle.
	 */
	__u64 vm_handle;

	/** @exec_queue_handle: unique handle for this exec queue */
	__u64 exec_queue_handle;

	/** @engine_class: engine class, a %DRM_XE_ENGINE_CLASS_* value */
	__u32 engine_class;

	/** @width: width of exec queue, how many lrcs (handles) it has */
	__u32 width;

	/** @lrc_handle: array of lrc handles */
	__u64 lrc_handle[] __counted_by(width);
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind - VM Bind Event
 *
 * When the client (debuggee) calls the vm_bind_ioctl with the
 * DRM_XE_VM_BIND_OP_[ADD|REMOVE]_DEBUG_DATA operation, the following event
 * sequence will be created (for the debugger)::
 *
 *  ┌───────────────────────┐
 *  │  EVENT_VM_BIND        ├──────────────────┬─┬┄┐
 *  └───────────────────────┘                  │ │ ┊
 *      ┌──────────────────────────────────┐   │ │ ┊
 *      │ EVENT_VM_BIND_OP_DEBUG_DATA #1   ├───┘ │ ┊
 *      └──────────────────────────────────┘     │ ┊
 *                      ...                      │ ┊
 *      ┌──────────────────────────────────┐     │ ┊
 *      │ EVENT_VM_BIND_OP_DEBUG_DATA #n   ├─────┘ ┊
 *      └──────────────────────────────────┘       ┊
 *                                                 ┊
 *      ┌┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┐       ┊
 *      ┊ EVENT_UFENCE                     ├┄┄┄┄┄┄┄┘
 *      └┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┘
 *
 * Discovery replays the debug data a vm already has the same way: one
 * VM_BIND for the vm, with @flags zero, followed by an
 * EVENT_VM_BIND_OP_DEBUG_DATA with %PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE for each
 * entry, as if a single bind had added them all.
 *
 * All the events below VM_BIND will reference the VM_BIND
 * they associate with, by field .vm_bind_ref_seqno.
 *
 * EVENT_UFENCE only follows a VM_BIND with
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE set in @flags, which is set
 * when the client attached a sync of type %DRM_XE_SYNC_TYPE_USER_FENCE to
 * its vm_bind_ioctl(). The user fence of a bind without debug data
 * operations, which sends no VM_BIND, is neither reported nor held.
 * EVENT_UFENCE is not sent, even with the flag set, if the
 * vm_bind_ioctl() fails after the ops were executed and the fence is
 * never signalled.
 *
 * When EVENT_UFENCE is sent by the driver, all the operations of the
 * original vm_bind_ioctl() have completed, not only its debug data ones.
 * Memory in a debug data [addr, range] is then present, and accessible
 * through PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, if this bind or an earlier one
 * mapped it. Accessing it before the related EVENT_UFENCE leads to
 * undefined results, as bind operations are asynchronous and the backing
 * storage might not be there yet when VM_BIND is received.
 *
 * Client's UFENCE sync will be held by the driver: client's
 * drm_xe_wait_ufence will not complete and the value of the ufence
 * won't appear until ufence is acked by the debugger process calling
 * PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT with the event_ufence.base.seqno.
 * This will signal the fence, .value will update and the wait will
 * complete allowing the client to continue.
 *
 */
struct prelim_drm_xe_eudebug_event_vm_bind {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_handle: VM handle for this bind */
	__u64 vm_handle;

	/**
	 * @flags: Bind specific flags
	 *
	 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE: the bind has a user
	 * fence attached, so EVENT_UFENCE may follow, see above.
	 */
	__u32 flags;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE (1 << 0)

	/** @num_bind_ops: How many [ADD|REMOVE]_DEBUG_DATA operations this bind has */
	__u32 num_bind_ops;
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data - VM Bind Op Debug Data Event
 *
 * When the target drm client issues a vm bind, each operation of type
 * %PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA or %PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA
 * will generate an event of this type. For reference see
 * :c:type:`prelim_drm_xe_vm_bind_op_ext_debug_data`.
 */
struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_bind_ref_seqno: Parent :c:member:`prelim_drm_xe_eudebug_event_vm_bind.base.seqno` */
	__u64 vm_bind_ref_seqno;

	/** @addr: Address of the debug data mapping */
	__u64 addr;

	/** @range: Range of the debug data mapping */
	__u64 range;

	/** @flags: Debug data flags */
	__u64 flags;

	/** @offset: Offset into the debug data file */
	__u64 offset;

	/** @reserved: Reserved, always zero */
	__u64 reserved;

	/**
	 * @pseudopath: Pseudopath when
	 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set in @flags, zero
	 * otherwise
	 */
	__u64 pseudopath;

	/**
	 * @pathname: Path to the debug data file
	 *
	 * Present only when %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is not
	 * set in @flags, and covered by
	 * :c:member:`prelim_drm_xe_eudebug_event.len` rather than by a fixed size:
	 * the event is as long as the path it carries. The path is NUL
	 * terminated and the terminator is included in @len, which may then
	 * be padded with further zeroes to keep the event size aligned, so
	 * read it as a string rather than taking the whole tail of the
	 * event as the name.
	 */
	char pathname[];
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind_ufence - User Fence Event
 *
 * Delivered when the operations of a vm bind reported as a
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND with
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE have completed, before the
 * client's user fence for that bind is signalled. See
 * :c:type:`prelim_drm_xe_eudebug_event_vm_bind`. This event will have
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE and %PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK set in
 * :c:member:`prelim_drm_xe_eudebug_event.flags` and upon receiving this event
 * you need to ack it with PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT, see
 * :c:type:`prelim_drm_xe_eudebug_ack`.
 */
struct prelim_drm_xe_eudebug_event_vm_bind_ufence {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_bind_ref_seqno: Parent :c:member:`prelim_drm_xe_eudebug_event_vm_bind.base.seqno` */
	__u64 vm_bind_ref_seqno;
};

/**
 * struct prelim_drm_xe_eudebug_ack - Deliver ack for an event
 *
 * If event base.flags has PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK set,
 * then the associated resource processing is held for client and
 * thus held for the debugger. In order to release the client,
 * ack needs to be delivered with PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT.
 * Each such event is acked once. When the connection is disconnected,
 * including by the debugger closing it, everything still held is
 * released as if acked.
 *
 * The ioctl returns -EINVAL if @seqno is not that of an event waiting for an
 * ack, which includes one already acked, and -ENOTCONN once the
 * connection has been disconnected.
 */
struct prelim_drm_xe_eudebug_ack {
	/** @type: Type, must be zero */
	__u32 type;

	/** @flags: Flags, must be zero */
	__u32 flags;

	/** @seqno: Seqno of event that is to be acked */
	__u64 seqno;

	/** @reserved: Reserved field, must be zero. */
	__u64 reserved;
};

/**
 * struct prelim_drm_xe_eudebug_vm_open - Open a target vm
 *
 * Open target VM for reading and writing with PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN.
 *
 * File descriptor is returned which can be used with pread and pwrite
 * to inspect and modify the target VM.
 *
 * Multiple operations can be synced with calling fsync(fd). The
 * fsync will time out if the VM can't be guaranteed to be in sync, see
 * @timeout_ns. Caller should re-read the state with pread again.
 *
 * pread() and pwrite() take a vm address as the offset. Like accesses
 * through ptrace, a transfer carries on across adjacent mappings. It
 * comes back short where it reaches an address no mapping covers, or
 * where an access fails after some bytes were already transferred.
 * Errors worth telling apart:
 *
 * - -EINVAL if no mapping of this vm covers the offset, or the vm handle
 *   has gone. Retrying does not help until the target binds the range.
 *   Mappings whose backing store the CPU cannot reach, such as imported
 *   dma-bufs, fail with -EINVAL as well, as do buffer objects the target
 *   marked purgeable (DONTNEED) or the kernel already purged.
 * - -EINTR if the wait for the backing store to be ready was interrupted.
 * - -ENOTCONN if the debug target is gone.
 * - -ESRCH if the mapping is a userptr whose address space can no longer
 *   be reached.
 * - -ENOSPC from pwrite() at an offset at or past the end of the vm.
 *   pread() returns 0 there.
 * - -ENOMEM, -EFAULT, -EIO or -ENODATA if a bounce buffer could not be
 *   allocated, the user buffer is bad, or the backing store could not
 *   be accessed.
 * - -ECANCELED if the device is wedged, and -ENODEV if it is gone.
 * - -ETIMEDOUT from fsync() if the flush did not complete within
 *   @timeout_ns. The vm may be out of sync, so pread() again.
 *
 */
struct prelim_drm_xe_eudebug_vm_open {
	/** @extensions: Reserved for future extensions, must be zero */
	__u64 extensions;

	/** @vm_handle: handle of vm to be accessed */
	__u64 vm_handle;

	/** @flags: flags, must be zero */
	__u64 flags;

	/**
	 * @timeout_ns: Timeout value in nanoseconds
	 *
	 * Bounds each hardware wait of an fsync() on the returned fd.
	 * fsync() flushes, and waits on, every engine that supports
	 * debugging in turn, so one call can take a multiple of this value.
	 * The flush waits on hardware while holding a device wide lock, so
	 * the value is capped: anything above 10 seconds is rejected with
	 * -EINVAL. 0 selects the cap. The value is rounded up to
	 * microseconds.
	 */
	__u64 timeout_ns;
};

/**
 * struct prelim_drm_xe_eudebug_eu_control - Control EU states
 *
 * Issue commands to execution units in hardware.
 *
 * With PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL debugger can
 * interrupt all threads on execution units, query thread
 * state and resume execution.
 *
 * :c:member:`prelim_drm_xe_eudebug_eu_control.seqno`
 * will be updated to the timeline point when
 * the command was issued.
 *
 * :c:member:`prelim_drm_xe_eudebug_eu_control.cmd` can
 * be following:
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL*
 *  will instruct hardware to stop all threads on EUs
 *  for exec_queue:lrc. This command takes no bitmask, so
 *  :c:member:`prelim_drm_xe_eudebug_eu_control.bitmask_size`
 *  must be set to zero.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED*
 *  returns the bitmask for threads that are
 *  in so called attention state.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME*
 *  resumes the threads whose bit is set in the bitmask.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK*
 *  unlocks the interrupted threads.
 */
struct prelim_drm_xe_eudebug_eu_control {
	/** @cmd: Command for execution units */
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL	0
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED		1
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME		2
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK		3
	__u32 cmd;

	/** @flags: Flags, must be set to zero */
	__u32 flags;

	/** @seqno: Seqno, must be set to zero */
	__u64 seqno;

	/** @exec_queue_handle: Exec queue handle for the command */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the command */
	__u64 lrc_handle;

	/** @reserved: Reserved field, must be set to zero */
	__u32 reserved;

	/**
	 * @bitmask_size: Bitmask size in bytes
	 *
	 * Only the leading bytes that fit are used. If this differs from
	 * the size the hardware bitmask needs, it is overwritten with that
	 * size on return, so a short buffer can be grown and the command
	 * retried. RESUME does not take a short buffer: it fails with
	 * -EINVAL and resumes nothing, but still reports the size.
	 */
	__u32 bitmask_size;

	/** @bitmask_ptr: Bitmask pointer, each bit is one thread */
	__u64 bitmask_ptr;
};

/**
 * struct prelim_drm_xe_eudebug_event_eu_attention - EU Attention Event
 *
 * Whenever there is any thread in halted/attentions state, this
 * event will be delivered. The event will be delivered periodically
 * until there are no attentions detected.
 *
 */
struct prelim_drm_xe_eudebug_event_eu_attention {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @exec_queue_handle: Exec queue handle for the attentions */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the attentions */
	__u64 lrc_handle;

	/**
	 * @flags: Reserved for future use, reads as zero
	 *
	 * Event wide flags are carried in
	 * :c:member:`prelim_drm_xe_eudebug_event_eu_attention.base`.
	 */
	__u32 flags;

	/** @bitmask_size: Bitmask size in bytes for bitmask[] */
	__u32 bitmask_size;

	/**
	 * @bitmask: Attention bits, one per thread
	 *
	 * @bitmask_size is always a multiple of 4, and the array is 8 byte
	 * aligned within the event, so it can be scanned as u32 or u64
	 * words instead of byte at a time. The content is hardware register
	 * state in native endianness.
	 */
	__u8 bitmask[];
};

/**
 * struct prelim_drm_xe_eudebug_event_sync_host - SYNC_HOST
 *
 * This message delivers information that for given @exec_queue_handle and
 * @lrc_handle Thread(s) has been stopped due to breakpoint, interrupt,
 * pagefault or exception. Unlike attention event, which is state triggered,
 * this event is generated only on state transition. Therefore, one or few
 * events may arrive and after that no future reminders about stopped threads
 * shall be expected.
 */
struct prelim_drm_xe_eudebug_event_sync_host {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @exec_queue_handle: Exec queue handle for the sync_host */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the sync_host */
	__u64 lrc_handle;
};

/*
 * IGT only: the events below are not part of the KMD PRELIM uAPI yet, their
 * numbers are kept free there. They stay declared so that the tests using
 * them build.
 */
#define PRELIM_DRM_XE_EUDEBUG_EVENT_PAGEFAULT		11
#define PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE_PLACEMENTS	13

/**
 * struct prelim_drm_xe_eudebug_event_pagefault - EU Pagefault Event
 *
 * Delivered when a thread of a debuggable exec queue takes a pagefault that
 * the debugger is expected to resolve. The EUs are halted while the fault is
 * handled, and the attention state is captured on the way in and on the way
 * out, so that the threads the fault itself stopped can be told apart from
 * the ones that were already halted.
 */
struct prelim_drm_xe_eudebug_event_pagefault {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @exec_queue_handle: Exec queue handle for the faulting threads */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the faulting threads */
	__u64 lrc_handle;

	/**
	 * @flags: Reserved for future use, reads as zero
	 *
	 * Event wide flags are carried in
	 * :c:member:`prelim_drm_xe_eudebug_event_pagefault.base`.
	 */
	__u32 flags;

	/** @bitmask_size: Combined size in bytes of the bitmaps in bitmask[] */
	__u32 bitmask_size;

	/** @pagefault_address: The address that faulted */
	__u64 pagefault_address;

	/**
	 * @bitmask: Three attention bitmaps back to back, one bit per thread
	 *
	 * @bitmask_size covers all three, so each one is @bitmask_size / 3
	 * bytes, and they appear in this order:
	 *
	 *  - before: threads already in attention when the fault arrived
	 *  - after: threads that halted in response to the fault being
	 *    taken. A thread still stalled on the fault itself cannot run
	 *    the instruction that would halt it, so it does not appear
	 *    here; if every thread faulted, this is empty
	 *  - resolved: threads in attention once the fault was serviced,
	 *    which is where threads from the second group turn up
	 *
	 * Each has the same layout, alignment and endianness as
	 * :c:member:`prelim_drm_xe_eudebug_event_eu_attention.bitmask`.
	 */
	__u8 bitmask[];
};

struct prelim_drm_xe_eudebug_event_exec_queue_placements {
	struct prelim_drm_xe_eudebug_event base;
	__u64 vm_handle;
	__u64 exec_queue_handle;
	__u64 lrc_handle;
	__u32 num_placements;
	__u32 pad;
	/**
	 * @instances: user pointer to num_placements sized array of struct
	 * drm_xe_engine_class_instance
	 */
	__u64 instances[];
};

/* END: EU debug */

/*
 * enum prelim_drm_xe_hwtrace_open_properties - HWTRACE OBSERVATION stream properties
 *
 * The list of hwtrace stream properties that are specified on
 * DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation when observation_type is
 * HWTRACE stream.
 *
 * Stream params are specified as a chain of @drm_xe_ext_set_property
 * struct's, with @property values from @prelim_drm_xe_hwtrace_open_properties
 * and @xe_user_extension base.name set to
 * @PRELIM_DRM_XE_HWTRACE_EXTENSION_SET_OPEN_PROPERTY.
 * @param field in struct @drm_xe_observation_param points to the first
 * @drm_xe_ext_set_property struct.
 *
 * When opening an hwtrace stream, the user should:
 * 1. Populate chain of user extension structs defining hwtrace configuration,
 *    (struct prelim_drm_xe_hwtrace_cmd_*).
 *    This is used to configure the hardware trace fabric specified in
 *    @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX.
 *    The address of this configuration chain is provided by
 *    @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS
 * 2. Allocate GEM object in system memory that will be used as a cyclic buffer
 *    where encoded trace events will be recorded by the trace fabric.
 *    The GEM object must be created as "external", meaning without restricted
 *    to specific vm.
 *    The GEM object will be pinned until the stream is closed.
 * 3. Bind the above GEM object to device address in a user created vm.
 *    The device virtual address is given by @DRM_XE_HWTRACE_PROPERTY_TRCBUF_ADDR.
 *
 * On successful return the ioctl returns a file descriptor for the trace
 * stream which may be used with poll and read for receiving captured trace
 * data. Also the ioctls DRM_XE_OBSERVATION_IOCTL_* are supported.
 */
enum prelim_drm_xe_hwtrace_open_property_id {
#define PRELIM_DRM_XE_HWTRACE_EXTENSION_SET_OPEN_PROPERTY	128
	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX: Index of the device trace
	 * fabric.
	 * This property must be specified, EINVAL error is returned if not
	 * specified, or out of range.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX = PRELIM_DRM_XE_HWTRACE_EXTENSION_SET_OPEN_PROPERTY,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_VM_ID: Handle to user vm where the
	 * trace buffer is bound.
	 * This property must be specified, EINVAL error is returned otherwise.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_VM_ID,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_TRCBUF_ADDR: Device address of cyclic
	 * trace buffer (bound to vm_id, specified with
	 * DRM_XE_HWTRACE_PROPERTY_VM_ID).
	 * This property must be specified, EINVAL error is returned otherwise.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_TRCBUF_ADDR,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_TRCBUF_SIZE: Size of the trace cyclic
	 * buffer.
	 * Must be power of two and up to 128MB.
	 * This property must be specified, EINVAL error is returned otherwise.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_TRCBUF_SIZE,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS: User address of
	 * the first chain of user extension structs defining hwtrace configuration
	 * (struct prelim_drm_xe_hwtrace_cmd_*)
	 * This property must be specified once, EINVAL error is returned otherwise.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_NOTIFY_SIZE: The size of available
	 * data in the trace buffer that must exist before notifying user-space
	 * that data is available.
	 * Must be power-of-two, not zero, and less than
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_TRCBUF_SIZE
	 * When not specified, defaults to half TRCBUF_SIZE.
	 * When @PRELIM_DRM_XE_HWTRACE_PROPERTY_HOST_POLL_US is not specified and
	 * the device support interrupt notification, the value of NOTIFY_SIZE should
	 * also be at least 2MB.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_NOTIFY_SIZE,

	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_HOST_POLL_US: The frequency of
	 * polling from host for available trace data. Can be 0 for devices
	 * that support interrupt notifications, in which case no host polling
	 * will be made.
	 * The ioctl will fail with ERANGE error if the value specified is
	 * not supported.
	 * When omitted a driver default value will be used unless interrupt
	 * notifications are supported.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_HOST_POLL_US,
};

/**
 * enum prelim_drm_xe_hwtrace_enable_disable_properties - HWTRACE OBSERVATION stream
 * enable/disable operation properties.
 *
 * The enable/disable ioctls for a HWTRACE OBSERVATION stream
 * (DRM_XE_OBSERVATION_IOCTL_ENABLE and DRM_XE_OBSERVATION_IOCTL_DISABLE when
 *  called on a OBSERVATION stream fd, created with observation_type ==
 *  PRELIM_DRM_XE_OBSERVATION_TYPE_HWTRACE)
 * Receives a list of params which control the enable/disable operation
 *
 * These params are specified as a chain of @drm_xe_ext_set_property
 * struct's, with @property values from enum
 * @prelim_drm_xe_hwtrace_enable_disable_properties and @xe_user_extension
 * base.name set to @PRELIM_DRM_XE_HWTRACE_EXTENSION_EN_DIS_SET_PROPERTY.
 * The argument of the ioctl is the first element in the chain.
 */
enum prelim_drm_xe_hwtrace_enable_disable_properties {
#define PRELIM_DRM_XE_HWTRACE_EXTENSION_EN_DIS_SET_PROPERTY	128
	/**
	 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_EN_DIS_CMDS: User address of
	 * the first chain of user extension structs defining hwtrace sources to
	 * enable or disable. (struct prelim_drm_xe_hwtrace_cmd_en_dis).
	 * This property must be specified once, EINVAL error is returned otherwise.
	 */
	PRELIM_DRM_XE_HWTRACE_PROPERTY_EN_DIS_CMDS =
				PRELIM_DRM_XE_HWTRACE_EXTENSION_EN_DIS_SET_PROPERTY,
};

#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_HW_EVENTS	0
#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_FW_EVENTS	1
#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_BMON		2
#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_SPMU		3
#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_REG_SAMPLER	4
#define PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_MEM_WRITE_MONITOR	5
#define PRELIM_DRM_XE_HWTRACE_CMD_ENABLE_DISABLE	6

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_hw_events - configure hw events trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_hw_events {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_HW_EVENTS
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the events trace source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_event_sources' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/* @source_id: 7-bit source ID to set for this STPv2 trace source */
	__u8 source_id;
	/* @he_master: STPv2 master to assign for hw events from this trace source */
	__u8 he_master;
	/* @pad: padding for alignment */
	__u8 pad[2];
	/* @he_mask: bitmask to select hw events to capture, bit N select event N */
	__u64 he_mask;
	/**
	 * @sp_mask: bitmask to select payload events to captue.
	 *   sp_mask[0] select events 0-63
	 *   sp_mask[1] select events 63-127
	 */
	__u64 sp_mask[2];
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_fw_events - configure firmware events trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_fw_events {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_FW_EVENTS
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the firmware events trace source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_fw_event_sources' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/**
	 * @group_mask: select which group of firmware events to capture.
	 *   bit N select group N.
	 */
	__u32 group_mask;
	/* @source_id: 7-bit source ID to set for this STPv2 trace source */
	__u8 source_id;
	/* @pad: padding for alignment */
	__u8 pad[7];
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_bmon - configure a bus monitor trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_bmon {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_BMON
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the bmon trace source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_bmon_sources' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/* @master: STPv2 master to assign for trace events from this bmon source */
	__u8 master;
	/* @pad0: padding for alignment */
	__u8 pad0[3];
	/**
	 * @capture_win: number of bus cycles for each statistics report.
	 *    Must be power of two.
	 */
	__u16 capture_win;
	/**
	 * @capture_subwin: number of bus cycles to measure for each statistics sample
	 *    within the capture window. Must be power of two and less equal @capture_win.
	 */
	__u16 capture_subwin;

	/* @flags: bmon config flags to control which bus stats to report */
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_READ	(1 << 0)
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_WRITE	(1 << 1)
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_BW	(1 << 2)
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_LATENCY	(1 << 3)
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_OUTSTANDING	(1 << 4)
#define PRELIM_DRM_XE_HWTRACE_BMON_EN_READ_COMPL_BW	(1 << 5)
#define PRELIM_DRM_XE_HWTRACE_BMON_COMPRESS	(1 << 6)
	__u32 flags;

	/**
	 * below fields filters bus transactions for statistics report
	 * based on AXI transaction attributes.
	 */
	__u8 axcache_mask;
	__u8 axcache_val;
	__u8 axprot_mask;
	__u8 axprot_val;
	__u8 axlock_mask;
	__u8 axlock_val;
	__u8 axsize_mask;
	__u8 axsize_val;
	__u8 axlen_mask;
	__u8 axlen_val;

	/* addr_range_mask: 4-bit mask to select address range filter. */
	__u8 addr_range_mask;
	/* @pad1: padding for alignment */
	__u8 pad1;
	/* @axuser_mask: mask for AXI trasaction's axuser value filter */
	__u64 axuser_mask;
	/* @axuser_val: value for AXI trasaction's axuser value filter */
	__u64 axuser_val;
	/**
	 * Filter bus transactions for statistics based on transaction address.
	 * For i < 4, if bit i is set in @addr_range_mask then transactions for
	 * address range @addr_start[i] to @addr_end[i] will be included.
	 * No address filtering is done when @addr_range_mask is set to zero.
	 */
	__u64 addr_start[4];
	__u64 addr_end[4];
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_spmu - configure a perf counters unit
 *    trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_spmu {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_CONFIG_SPMU
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the performance counters unit source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_spmu_sources' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/* @master: STPv2 master to assign for trace events from this source */
	__u8 master;
	/* @pad: padding for alignment */
	__u8 pad;
	/**
	 * @capture_win: number of bus cycles for each counters report.
	 */
	__u16 capture_win;
	/**
	 * @counter_event_sel: selects which hardware event number to count for each
	 *   of the possible performance counters.
	 *   when setting @counter_event_sel[i] = j:
	 *      if j == 0 then performance counter i is not enabled and not reported.
	 *      if j > 0 then performance counter i counts event number (j - 1 ) and
	 *      its value is reported to the trace each @capture_win cycles.
	 */
	__u16 counter_event_sel[16];
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_reg_sampler - configure a register sampler
 *    trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_reg_sampler {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_REG_SAMPLER
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the reg sampler unit source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_reg_samplers' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/**
	 * @reg_mask: mask to select registers to sample to trace fabric.
	 *   bit i select register index i.
	 */
	__u32 reg_mask;
	/* sample_freq: frequency of register values dump to trace */
	__u32 sample_freq;
	/**
	 * @fw_event_index: index of a firmware events trace source for the configured
	 *    fabric, (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property),
	 *    which will used to report the register values samples.
	 */
	__u32 fw_event_index;
	/* @fw_event_group: firmware event group index to use (0-31) for trace reports. */
	__u32 fw_event_group;
	/**
	 * @fw_event_first_ev: The first event number (within fw event group @fw_event_group)
	 *   to be used for reporting register values. If N registers are enabled in
	 *   @reg_mask then the register number according to the first bit set will get
	 *   reported on fw event @fw_event_first_ev, next enabled register on event
	 *   (@fw_event_first_ev + 1) and so on.
	 */
	__u32 fw_event_first_ev;
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_config_mem_write_monitor - configure a memory write
 *    monitor trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_CONFIG_PROPS property.
 * which is specified as part of DRM_XE_OBSERVATION_OP_STREAM_OPEN ioctl operation
 * when observation_type is HWTRACE stream.
 */
struct prelim_drm_xe_hwtrace_cmd_config_mem_write_monitor {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_MEM_WRITE_MONITOR
	 */
	struct drm_xe_user_extension base;
	/**
	 * @index: the index of the memory write monitor unit source for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 *    max index can be queried, see 'num_mem_write_monitors' in
	 *    struct @prelim_drm_xe_query_hwtrace_fabric.
	 */
	__u32 index;
	/* @pad: padding for alignment */
	__u32 pad;
	/* @size: size of address range to monitor writes */
	__u64 size;
	/**
	 * @address: starting address of memory range to monitor.
	 *
	 * Following restrictions apply to address, the STREAM_OPEN ioctl will
	 * fail with -EINVAL in case these restrictions are not met.
	 * 1) Address must be bound to the vm specified by
	 *    @PRELIM_DRM_XE_HWTRACE_PROPERTY_VM_ID
	 * 2) Address must reference a pinned memory object
	 * 3) It is user responsibility to keep the memory object bound and pinned
	 *    until the stream is closed.
	 */
	__u64 address;
	/** @reserved: Reserved */
	__u64 reserved[2];
};

/**
 * struct prelim_drm_xe_hwtrace_cmd_en_dis - enable or disable a trace source.
 *
 * This is user extension struct in a chain specified by
 * @PRELIM_DRM_XE_HWTRACE_PROPERTY_EN_DIS_CMDS property.
 * which is specified as part of enable/disable ioctls for a HWTRACE OBSERVATION
 * stream (DRM_XE_OBSERVATION_IOCTL_ENABLE and DRM_XE_OBSERVATION_IOCTL_DISABLE when
 * called on a OBSERVATION stream fd, created with observation_type ==
 *  PRELIM_DRM_XE_OBSERVATION_TYPE_HWTRACE).
 */
struct prelim_drm_xe_hwtrace_cmd_en_dis {
	/**
	 * @base: base user extension.
	 *   base.name must be set to PRELIM_DRM_XE_HWTRACE_CMD_ENABLE_DISABLE
	 */
	struct drm_xe_user_extension base;

	/**
	 * @source_type: trace source type to enable/disable,
	 *    See @prelim_drm_hwtrace_source_type for possible values
	 */
	__u32 source_type;

	/**
	 * @index: the index of the trace source (per-type) for the configured
	 *    fabric. (specified in @PRELIM_DRM_XE_HWTRACE_PROPERTY_FAB_IDX property).
	 */
	__u32 index;
	/* @enable: zero to disable the source, 1 to enable the source */
	__u8 enable;
	/* @pad: padding for alignment */
	__u8 pad;
	/**
	 * @counter_mask: must be zero when @source_type != PRELIM_DRM_XE_HWTRACE_SOURCE_TYPE_SPMU
	 *  or @enable==0, otherwise mask selects which performance counters of the unit to enable.
	 */
	__u16 counter_mask;
};

/**
 * struct prelim_drm_xe_hwtrace_status - Parameter struct to ioctl
 *      DRM_XE_OBSERVATION_IOCTL_STATUS when is called
 *      on a OBSERVATION stream fd, created with observation_type equal to
 *      PRELIM_DRM_XE_OBSERVATION_TYPE_HWTRACE.
 */
struct prelim_drm_xe_hwtrace_status {
	/** @extensions: Pointer to the first extension struct, if any. */
	__u64 extensions;
	/** @state: Returns the stream state, one of PRELIM_XE_HWTRACE_STATE_* */
	__u32 state;
#define PRELIM_XE_HWTRACE_STATE_DISABLED	0  /**< Trace capture is disabled */
#define PRELIM_XE_HWTRACE_STATE_ENABLED		1  /**< Trace capture is enabled */
#define PRELIM_XE_HWTRACE_STATE_DISABLING	2  /**< Async trace disable in progress */

	/* @pad: padding for alignment */
	__u32 pad;
	/** @reserved: Reserved */
	__u64 reserved[4];
};

/**
 * struct prelim_drm_xe_query_hwtrace_timestamp - Correlate CPU and device
 *    hwtrace timestamps.
 *
 * If a query is made with a struct drm_xe_device_query where .query is equal to
 * PRELIM_DRM_XE_DEVICE_QUERY_HWTRACE_TIMESTAMP, then the reply uses struct
 * prelim_drm_xe_query_hwtrace_timestamp in .data.
 * The struct is allocated by the user and .data points to this allocated
 * structure.
 *
 * The query returns the hwtrace timestamp counter and frequency,
 * In addition the query returns a set of cpu timestamps that indicate when the
 * hwtrace timestamp register was captured.
 */
struct prelim_drm_xe_query_hwtrace_timestamp {
	/** @extensions: MBZ, as no extension are currently defined for this ioctl */
	__u64 extensions;

	/**
	 * @clockid: This is input by the user and is the reference clock id for
	 * CPU timestamp. For definition, see clock_gettime(2) and
	 * perf_event_open(2). Supported clock ids are CLOCK_MONOTONIC,
	 * CLOCK_MONOTONIC_RAW, CLOCK_REALTIME, CLOCK_BOOTTIME, CLOCK_TAI.
	 */
	__s32 clockid;

	/* @pad: padding for alignment */
	__u32 pad;

	/**
	 * @timestamp: The hwtrace timestamp counter value.
	 */
	__u64 timestamp;

	/**
	 * @timestamp_freq: The hwtrace fabric timestamp counter frequency.
	 */
	__u64 timestamp_freq;

	/**
	 * @cpu_timestamp: CPU timestamp in ns. The timestamp is captured before
	 * reading the timestamp register using the reference clockid set by the
	 * user.
	 */
	__u64 cpu_timestamp;

	/**
	 * @cpu_delta: Time delta in ns captured around reading the lower dword
	 * of the timestamp register.
	 */
	__u64 cpu_delta;

	/** @reserved: Reserved */
	__u64 reserved[4];
};

/**
 * enum prelim_drm_hwtrace_source_type - Supported hwtrace source types
 */
enum prelim_drm_hwtrace_source_type {
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_HW_EVENTS: A trace source that generate hardware
	 *    events with timestamp, with or without data payload.
	 */
	PRELIM_XE_HWTRACE_SOURCE_HW_EVENTS = 0,
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_FW_EVENTS: A trace source of firmware generated
	 *    events.
	 */
	PRELIM_XE_HWTRACE_SOURCE_FW_EVENTS,
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_BMON: A Bus Monitor trace source which monitors
	 *    AXI transactions on a bus and report traffic, bandwidth and latency
	 *    statistics.
	 */
	PRELIM_XE_HWTRACE_SOURCE_BMON,
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_SPMU: A trace source of hardware counters which
	 *    can support up to N counters, each counter is configurable to count
	 *    different hardware events.
	 */
	PRELIM_XE_HWTRACE_SOURCE_SPMU,
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_REG_SAMPLER: A trace source which periodically
	 *    samples various hardware IP registers into the trace buffer.
	 */
	PRELIM_XE_HWTRACE_SOURCE_REG_SAMPLER,
	/**
	 * @PRELIM_XE_HWTRACE_SOURCE_MEM_WRITE_MON: A trace source which monitor
	 *    write transactions to a window of physical address.
	 */
	PRELIM_XE_HWTRACE_SOURCE_MEM_WRITE_MON,
};

/**
 * struct prelim_drm_xe_hwtrace_source_info - Describe info of hwtrace source type
 */
struct prelim_drm_xe_hwtrace_source_info {
	/** @extensions: MBZ, as no extension are currently defined */
	__u64 extensions;
	/** @source_type: hwtrace source type, see @prelim_drm_hwtrace_source_type */
	__u16 source_type;
	/** @num_instances: The number of instances of this source type */
	__u16 num_instances;
	/**
	 * @num_spmu_counters: zero if @source_type != PRELIM_XE_HWTRACE_SOURCE_SPMU,
	 *    otherwise, the number of counters supported by the SPMU source.
	 */
	__u16 num_spmu_counters;
	/** @pad: MBZ */
	__u16 pad;
	/** @reserved: Reserved */
	__u64 reserved[4];
};

/**
 * struct prelim_drm_xe_query_hwtrace_fabric - Query properties of a hwtrace fabric.
 *
 * If a query is made with a struct drm_xe_device_query where .query is equal to
 * PRELIM_DRM_XE_DEVICE_QUERY_HWTRACE_FABRIC, then the reply uses struct
 * prelim_drm_xe_query_hwtrace_fabric in .data.
 * The struct is allocated by the user and .data points to this allocated
 * structure.
 *
 * The query returns the hwtrace fabric attributes.
 */
struct prelim_drm_xe_query_hwtrace_fabric {
	/** @extensions: MBZ, as no extension are currently defined for this ioctl */
	__u64 extensions;

	/**
	 * @fab_idx: Index of the device trace fabric info to query. fabrics are indexed
	 *   from 0 to N.
	 *   EINVAL is returned if this value is out of range.
	 */
	__u32 fab_idx;

	/**
	 * @num_fabrics: Returns the total number of hwtrace fabrics on this device
	 */
	__u32 num_fabrics;

	/** @capabilities: Returns capability bits for that hwtrace fabric */
	__u64 capabilities;
#define PRELIM_DRM_XE_HWTRACE_CAPS_NOTIFY_INTR	(1 << 0)

	/** @num_source_info: number of trace source infos returned in @source_info */
	__u32 num_source_info;

	/* @pad: padding for alignment */
	__u32 pad;

	/** @reserved: Reserved */
	__u64 reserved[4];

	/** @source_info: info for all trace source types for this fabric */
	struct prelim_drm_xe_hwtrace_source_info source_info[];
};
#endif /* _XE_DRM_PRELIM_H_ */
