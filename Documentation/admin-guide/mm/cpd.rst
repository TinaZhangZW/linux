.. SPDX-License-Identifier: GPL-2.0-only

Cold page detection
===================

Cold page detection (CPD) records accesses to physical memory over a
sampling period. A provider drives a hardware CPD device or simulates
access logging in software. Each device covers a range of page frame
numbers (PFNs) on a NUMA node.

Windows and cycles
------------------

A window covers the physical memory described by one access bitmap.
Each bit represents 4 KiB or 2 MiB, as selected by ``page_mask``. For
example, a log with 2^22 entries at 4 KiB covers 16 GiB. The window
base address must be a multiple of the window size.

By default, each window must fit entirely inside the device range.
A provider that can log across the boundaries can set ``allow_edge_windows``.
CPD then includes the first and last aligned windows containing at least
one complete observation granule in the range. Both boundaries can fall
in the same window.

For example, a device covering [258, 322) GiB can use five aligned
16 GiB windows. The table gives physical addresses in GiB.

======  ===============  ==============  ==========
Window  Logged range     Usable range    Usable GiB
======  ===============  ==============  ==========
W0      [256, 272)       [258, 272)      14
W1      [272, 288)       [272, 288)      16
W2      [288, 304)       [288, 304)      16
W3      [304, 320)       [304, 320)      16
W4      [320, 336)       [320, 322)       2
======  ===============  ==============  ==========

At 4 KiB per bit, the first usable page of W0 is at bit 524288 in
the log. Use ``cpd_window_range()`` to find the usable PFNs in each
window and ``cpd_window_bit()`` to locate an entry relative to the aligned
base. Without edge windows only W1 through W3 fit.

A log bit cannot distinguish accesses on opposite sides of a boundary.
With 2 MiB logging, a granule extending beyond the device range is
therefore excluded in its entirety. Choose 4 KiB logging for page-level
coverage at such boundaries.

A cycle visits every configured window on a device once. Each device
has its own monitor thread. A slot holds one window's result until the
monitor returns it to the provider. The mode determines who advances
to the next window.

* In ``oneshot`` mode the monitor starts the provider once per window,
  reusing slot zero. A run covers one cycle.
* In ``loop`` mode the provider advances through a slot per window and
  wraps to slot zero for each new cycle. The monitor returns slots in
  order. The run uses the value of ``loop_num`` at startup.

Administration
--------------

Each provider registers a device under ``/sys/kernel/mm/cpd/cpd<N>/``.
Numbers are allocated at registration and may be reused. Check
``numa_node``, ``start_pfn`` and ``end_pfn`` to identify the physical range
before configuring a device. The end PFN is exclusive.

Set ``mode``, ``period_ms``, ``page_mask`` and ``log_entries`` while that
device's ``state`` is ``off``. Read back the initial window size on small
devices. Reduce ``log_entries`` first if a larger granule would make a
full window exceed the physical range.

For example, to run two devices independently from a root shell::

    cd /sys/kernel/mm/cpd
    echo loop > cpd0/mode
    echo 100 > cpd0/period_ms
    echo 10 > cpd0/loop_num
    echo on > cpd0/state
    echo oneshot > cpd1/mode
    echo 500 > cpd1/period_ms
    echo on > cpd1/state

    echo start > cpd0/run
    echo start > cpd1/run
    echo stop > cpd0/run
    cat cpd1/run

Reading ``run`` reports the selected device's status. Stopping or
unregistering one provider does not stop another. Writing ``stop``
preserves that device's targets. Writing ``off`` to ``state`` stops the
device and removes its targets. The next ``on`` creates an empty list.

Targets
-------

Register a virtual machine monitor by writing its host PID to the
device's ``targets/add_pid`` from the initial PID namespace. To monitor
a VM spanning multiple devices, register its PID separately on each
one. For example, with both devices enabled::

    echo "$vmm_pid" > cpd0/targets/add_pid
    echo "$vmm_pid" > cpd1/targets/add_pid
    echo "$vmm_pid" > cpd0/targets/remove_pid

The registration on cpd1 remains active. Each registration tracks the
current address space. A process that reuses the PID or replaces its
address space does not inherit the registration. CPD removes each
registration when the last user of that address space exits or switches
to another address space.

See Documentation/ABI/testing/sysfs-kernel-mm-cpd for the attributes.

Provider lifetime
-----------------

A provider embeds a ``struct cpd_device`` in its own zero-initialized
object. It fills in the physical range, window alignment policy, NUMA
node, name and callbacks before calling ``cpd_register_device()``.
For example, a simulator can keep its worker next to the common device::

    struct cpd_device_sim {
            struct task_struct *worker;
            struct cpd_device cpd;
    };

    static inline struct cpd_device_sim *to_cpd_sim(struct cpd_device *device)
    {
            return container_of(device, struct cpd_device_sim, cpd);
    }

The simulator calls ``cpd_register_device(&sim->cpd)``. Its start and
stop callbacks can use ``to_cpd_sim(device)`` to access the worker.
The core manages the sysfs directory, targets, monitor and buffers.
The provider must join all writers before its stop callback returns.
Serialize registration and unregistration for a given object. After
``cpd_unregister_device()`` returns, the provider may release the
enclosing allocation or register the same device again.
