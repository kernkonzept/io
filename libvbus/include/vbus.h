/*
 * (c) 2009 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *          Alexander Warg <warg@os.inf.tu-dresden.de>,
 *          Torsten Frenzel <frenzel@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
/**
 * \file vbus.h
 * Description of the vbus C API
 */
#pragma once

#include <l4/sys/compiler.h>
#include <l4/vbus/vbus_types.h>
#include <l4/sys/types.h>

/** Constants for device nodes */
enum {
  L4VBUS_NULL = -1L,            /**< NULL device */
  L4VBUS_ROOT_BUS = 0,          /**< Root device on the vbus */
};

/** Types of devices that can be created with l4vbus_create_device(). */
enum l4vbus_device_type {
  /**
   * Virtual PCI root bridge that places devices at the next free slot
   * if not specified otherwise.
   */
  L4VBUS_DEVICE_TYPE_PCI_BUS = 1,
  /**
   * Virtual PCI root bridge that places devices at the bus, device and
   * function number of the physical device if not specified otherwise.
   */
  L4VBUS_DEVICE_TYPE_PCI_BUS_IDENT = 2,
};

/** Flags that can be used with the ICU on a vbus device */
enum l4vbus_icu_src_types {
    /**
     * Flag to denote that the value should be interpreted as a device handle.
     *
     * This flag may be used in the `source` parameter in l4_icu_msi_info() to
     * denote that the ICU should interpret the source ID as a device handle.
     */
    L4VBUS_ICU_SRC_DEV_HANDLE = 1ULL << 63
};

/**
 * \defgroup l4vbus_module L4 Vbus functions
 * \{
 * C interface of the Vbus API.
 *
 * The virtual bus (Vbus) is a hierarchical (tree) structure of device nodes
 * where each device has a set of resources attached to it. Each virtual bus
 * provides an Icu (\ref l4_icu_api) for interrupt handling.
 *
 * The Vbus interface allows a client to find and query devices present on his
 * virtual bus. After obtaining a device handle for a specific device the
 * client can enumerate its resources.
 *
 * \includefile{l4/vbus/vbus.h}
 *
 * Refer to \ref L4vbus for the C++ API.
 */

L4_BEGIN_DECLS

/**
 * \copybrief L4vbus::Device::device_by_hid()
 * \param  vbus         Capability of the system bus
 * \param  parent       Handle to the parent to start the search
 *
 * \copydetails L4vbus::Device::device_by_hid()
 */
int L4_CV
l4vbus_get_device_by_hid(l4_cap_idx_t vbus, l4vbus_device_handle_t parent,
                         l4vbus_device_handle_t *child, char const *hid,
                         int depth, l4vbus_device_t *devinfo);

/**
 * \copybrief L4vbus::Device::next_device()
 * \param           vbus     Capability of the system bus
 * \param           parent   Handle to the parent device (use #L4VBUS_ROOT_BUS
 *                           for the system bus)
 * \param[in, out]  child    Handle of the device that precedes the device
 *                           that shall be returned. To start from the
 *                           beginning, `child` must be initialized with
 *                           #L4VBUS_NULL. If a device is found, its handle is
 *                           returned through this parameter.
 * \param           depth    Depth to look for
 * \param[out]      devinfo  Device information (might be NULL)
 *
 * \return 0 on success, else failure
 */
int L4_CV
l4vbus_get_next_device(l4_cap_idx_t vbus, l4vbus_device_handle_t parent,
                       l4vbus_device_handle_t *child, int depth,
                       l4vbus_device_t *devinfo);

/**
 * \copybrief L4vbus::Device::device()
 * \param vbus          Capability of the vbus to which the device is
 *                      connected.
 * \param dev           Device handle of the device from which to retrieve the
 *                      details.
 * \param[out] devinfo  Information structure which contains details about
 *                      the device. The pointer might be NULL.
 *
 * \retval 0           Success.
 * \retval -L4_ENODEV  No device with the given device handle `dev` could be
 *                     found.
 */
int L4_CV
l4vbus_get_device(l4_cap_idx_t vbus, l4vbus_device_handle_t dev,
                  l4vbus_device_t *devinfo);

/**
 * \copybrief L4vbus::Device::create_device()
 * \param vbus    Capability of the vbus.
 * \param parent  Handle of the parent device of the new device.
 * \copydetails L4vbus::Device::create_device()
 */
int L4_CV
l4vbus_create_device(l4_cap_idx_t vbus, l4vbus_device_handle_t parent,
                     enum l4vbus_device_type type, char const *name,
                     l4vbus_device_handle_t *new_dev);

/**
 * \copybrief L4vbus::Device::add_device()
 * \param      src_vbus    Capability of the vbus of the source device.
 * \param      src_dev     Handle of the source device on `src_vbus`.
 * \param      dst_vbus    Capability of the vbus to add the device to.
 * \param      dst_parent  Handle of the parent device on `dst_vbus`.
 * \param[out] dst_dev     Handle of the new device on `dst_vbus`.
 *
 * See L4vbus::Device::add_device() for the details.
 *
 * \retval 0           Success.
 * \retval -L4_EPERM   `dst_vbus` lacks the #L4_CAP_FPAGE_S right.
 * \retval -L4_EINVAL  The source device cannot be copied or it cannot be a
 *                     child of `dst_parent`.
 * \retval -L4_EEXIST  The device is on `dst_vbus` already.
 * \retval -L4_EBUSY   The resources of the device conflict with resources
 *                     on `dst_vbus`.
 * \retval -L4_ENOSPC  There is no free slot on the PCI bus.
 * \retval -L4_ENODEV  `dst_parent` or the source device does not exist.
 */
int L4_CV
l4vbus_add_device(l4_cap_idx_t src_vbus, l4vbus_device_handle_t src_dev,
                  l4_cap_idx_t dst_vbus, l4vbus_device_handle_t dst_parent,
                  l4vbus_device_handle_t *dst_dev);

/**
 * \copybrief L4vbus::Device::get_resource()
 * \param vbus  Capability of the vbus to which the device is connected.
 * \param dev   Device handle of the device on the vbus. The device handle can
 *              be obtained by using the l4vbus_get_device_by_hid() and
 *              l4vbus_get_next_device() functions.
 * \copydetails L4vbus::Device::get_resource()
 */
int L4_CV
l4vbus_get_resource(l4_cap_idx_t vbus, l4vbus_device_handle_t dev,
                    unsigned res_idx, l4vbus_resource_t *res);


/**
 * \copybrief L4vbus::Device::is_compatible()
 * \param  vbus Capability of the system bus
 * \param  dev  device handle for which the CID shall be tested
 * \copydetails L4vbus::Device::is_compatible()
 */
int L4_CV
l4vbus_is_compatible(l4_cap_idx_t vbus, l4vbus_device_handle_t dev,
                     char const *cid);

/**
 * \brief Get the HID (hardware identifier) of a device
 *
 * \param  vbus         Capability of the system bus
 * \param  dev          Handle of the device
 * \param  hid          Pointer to a buffer for the HID string
 * \param  max_len      The size of the buffer (\a hid)
 *
 * \return the length of the HID string on success, else failure
 */
int L4_CV
l4vbus_get_hid(l4_cap_idx_t vbus, l4vbus_device_handle_t dev, char *hid,
               unsigned long max_len);

/**
 * \brief Get the bus-specific address of a device
 *
 * \param       vbus    Capability of the system bus
 * \param       dev     Handle of the device
 * \param[out]  adr     Address
 *
 * \retval L4_EOK      Success.
 * \retval -L4_ENOSYS  Device has no valid address.
 */
int L4_CV
l4vbus_get_adr(l4_cap_idx_t vbus, l4vbus_device_handle_t dev, l4_uint32_t *adr);

/**
 * Request an IO port resource.
 *
 * \param     vbus  Capability of the system bus.
 * \param[in] res   The IO port resource to be requested from the bus.
 *
 * \retval 0           Success.
 * \retval -L4_EINVAL  Resource is not an IO port resource.
 * \retval -L4_ENOENT  No matching IO port resource found.
 *
 * If any IO port resource is found that contains the requested IO port range
 * the IO ports are obtained.
 */
int L4_CV
l4vbus_request_ioport(l4_cap_idx_t vbus, l4vbus_resource_t const *res);

/**
 * Flags for l4vbus_assign_dma_domain().
 */
enum L4vbus_dma_domain_assign_flags
{
  /** Unbind the given DMA space from the DMA domain. */
  L4VBUS_DMAD_UNBIND = 0,
  /** Bind the given DMA space to the DMA domain. */
  L4VBUS_DMAD_BIND   = 1,
  /** The given DMA space is an L4Re::Dma_space */
  L4VBUS_DMAD_L4RE_DMA_SPACE = 0,
};

/**
 * Bind or unbind a kernel \ref l4_kernel_object_dmar_space or a
 * L4Re::Dma_space to a DMA domain.
 * \param vbus       Capability of the system bus
 * \param domain_id  DMA domain ID (resource address of DMA domain found on
 *                   the vBUS). If the value is ~0U the DMA space of the whole
 *                   vBUS is used.
 * \param flags      A combination of #L4vbus_dma_domain_assign_flags.
 * \param dma_space  The DMA space capability to bind, this must
 *                   be an L4Re::Dma_space. For unbind the `dma_space` is
 *                   ignored and should be L4_INVALID_CAP.
 *
 * \retval 0           Operation completed successfully.
 * \retval -L4_ENOENT  The vbus does not support a global DMA domain or no DMA
 *                     domain could be found.
 * \retval -L4_EINVAL  Invalid argument used.
 * \retval -L4_EBUSY   DMA domain is already active, this means another DMA
 *                     space is already assigned.
 */
int L4_CV
l4vbus_assign_dma_domain(l4_cap_idx_t vbus, unsigned domain_id,
                         unsigned flags, l4_cap_idx_t dma_space);

/**
 * Release a previously requested IO port resource.
 *
 * \param     vbus  Capability of the system bus.
 * \param[in] res   The IO port resource to be released from the bus.
 *
 * \return >=0 on success, <0 on error.
 */
int L4_CV
l4vbus_release_ioport(l4_cap_idx_t vbus, l4vbus_resource_t const *res);

/**
 * \brief Get capability of ICU.
 *
 * \param  vbus         Capability of the system bus.
 * \param  icu          ICU device handle.
 * \param  cap          Capability slot for the capability.
 *
 * \return 0 on success, else failure
 */
int L4_CV
l4vbus_vicu_get_cap(l4_cap_idx_t vbus, l4vbus_device_handle_t icu,
                    l4_cap_idx_t cap);

L4_END_DECLS

/** \} */
