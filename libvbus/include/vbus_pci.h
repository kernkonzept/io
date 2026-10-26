/*
 * (c) 2009 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *          Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <l4/sys/compiler.h>
#include <l4/vbus/vbus_types.h>
#include <l4/sys/types.h>

/**
 * \ingroup l4vbus_module
 * \defgroup l4vbus_pci_module L4vbus PCI functions
 * \{
 */


L4_BEGIN_DECLS

/**
 * \copybrief L4vbus::Pci_host_bridge::cfg_read()
 * \param vbus   Capability of the system bus
 * \param handle Device handle of the PCI root bridge
 * \copydetails L4vbus::Pci_host_bridge::cfg_read()
 */
int L4_CV
l4vbus_pci_cfg_read(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                    l4_uint32_t bus, l4_uint32_t devfn,
                    l4_uint32_t reg, l4_uint32_t *value, l4_uint32_t width);

/**
 * \copybrief L4vbus::Pci_host_bridge::cfg_write()
 * \param vbus   Capability of the system bus
 * \param handle Device handle of the PCI root bridge
 * \copydetails L4vbus::Pci_host_bridge::cfg_write()
 */
int L4_CV
l4vbus_pci_cfg_write(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                     l4_uint32_t bus, l4_uint32_t devfn,
                     l4_uint32_t reg, l4_uint32_t value, l4_uint32_t width);

/**
 * \copybrief L4vbus::Pci_host_bridge::irq_enable()
 * \param vbus   Capability of the system bus
 * \param handle Device handle of the PCI root bridge
 * \copydetails L4vbus::Pci_host_bridge::irq_enable()
 */
int L4_CV
l4vbus_pci_irq_enable(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                      l4_uint32_t bus, l4_uint32_t devfn,
                      int pin, unsigned char *trigger,
                      unsigned char *polarity);

/**
 * \copybrief L4vbus::Pci_host_bridge::add_device()
 * \param      src_vbus    Capability of the vbus of the source device.
 * \param      src_dev     Handle of the source device on `src_vbus`.
 * \param      dst_vbus    Capability of the vbus to add the device to.
 * \param      dst_parent  Handle of the PCI root bridge on `dst_vbus`.
 * \param      dst_addr    PCI address of the new device on `dst_vbus`.
 * \param[out] dst_dev     Handle of the new device on `dst_vbus`.
 *
 * See L4vbus::Pci_host_bridge::add_device() for the details.
 *
 * \retval 0           Success.
 * \retval -L4_EPERM   `dst_vbus` lacks the #L4_CAP_FPAGE_S right.
 * \retval -L4_EINVAL  The source device is no PCI device, it cannot be
 *                     copied, `dst_addr` is invalid or `dst_parent` is no
 *                     PCI root bridge.
 * \retval -L4_EEXIST  The device is on `dst_vbus` already or `dst_addr` is
 *                     in use already.
 * \retval -L4_EBUSY   The resources of the device conflict with resources
 *                     on `dst_vbus`.
 * \retval -L4_ENODEV  `dst_parent` or the source device does not exist.
 */
int L4_CV
l4vbus_pci_add_device(l4_cap_idx_t src_vbus, l4vbus_device_handle_t src_dev,
                      l4_cap_idx_t dst_vbus, l4vbus_device_handle_t dst_parent,
                      l4_uint32_t dst_addr, l4vbus_device_handle_t *dst_dev);


/**
 * \copybrief L4vbus::Pci_dev::cfg_read()
 * \param vbus   Capability of the system bus
 * \param handle Device handle of the PCI device
 * \copydetails L4vbus::Pci_dev::cfg_read()
 */
int L4_CV
l4vbus_pcidev_cfg_read(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                       l4_uint32_t reg, l4_uint32_t *value, l4_uint32_t width);

/**
 * \copybrief L4vbus::Pci_dev::cfg_write()
 * \param  vbus         Capability of the system bus
 * \param  handle       Device handle of the PCI device
 * \copydetails L4vbus::Pci_dev::cfg_write()
 */
int L4_CV
l4vbus_pcidev_cfg_write(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                        l4_uint32_t reg, l4_uint32_t value, l4_uint32_t width);

/**
 * \copybrief L4vbus::Pci_dev::irq_enable()
 * \param  vbus         Capability of the system bus
 * \param  handle       Device handle of the PCI device
 * \copydetails L4vbus::Pci_dev::irq_enable()
 */
int L4_CV
l4vbus_pcidev_irq_enable(l4_cap_idx_t vbus, l4vbus_device_handle_t handle,
                         unsigned char *trigger,
                         unsigned char *polarity);



/**\}*/
L4_END_DECLS
