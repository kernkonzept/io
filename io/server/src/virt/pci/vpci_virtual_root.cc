/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "debug.h"
#include "vpci.h"
#include "vpci_pci_bridge.h"
#include "vpci_proxy_dev.h"
#include "virt/vbus.h"
#include "virt/vbus_factory.h"

#include <l4/vbus/vbus_pci-ops.h>

namespace Vi {

/**
 * \brief A virtual Host-to-PCI bridge.
 */
class Pci_vroot : public Vi::Pci_bridge
{
public:

  explicit Pci_vroot();

  char const *type_name() const override
  { return "virtual PCI root"; }

  ~Pci_vroot() {}

  char const *hid() const override
  { return "PNP0A03"; }

  Io_irq_pin::Msi_src *find_msi_src(Msi_src_info si) override;

private:
  /// The vBUS PCI root interface of the bridge, provided as device feature.
  class Pci_root_feature : public Vi::Dev_feature
  {
  public:
    explicit Pci_root_feature(Pci_vroot *root) : _root(root) {}

    int dispatch(l4_umword_t rights, l4_uint32_t func,
                 L4::Ipc::Iostream &ios) override;

    l4_uint32_t interface_type() const override
    { return 1 << L4VBUS_INTERFACE_PCI; }

    bool match_hw_feature(const Hw::Dev_feature*) const override
    { return false; }

    // The feature always belongs to its PCI root bridge.
    void set_host(Vi::Device *) override {}
    Vi::Device *host() const override { return _root; }

  private:
    Pci_vroot *_root;
  };

public:
  int cfg_read(L4::Ipc::Iostream &ios);
  int cfg_write(L4::Ipc::Iostream &ios);
  int irq_enable(L4::Ipc::Iostream &ios);
  int rpc_add_device(l4_umword_t rights, L4::Ipc::Iostream &ios);
};

// -----------------------------------------------------------------------
// Virtual PCI root bridge with identity mapping of phys devices
// -----------------------------------------------------------------------


class Pci_vroot_id : public Vi::Pci_vroot
{
public:
  /**
   * Add a PCI device at the bus, device and function number of the
   * physical device.
   *
   * Devices on a bus other than 0 are placed behind a PCI-to-PCI bridge for
   * that bus. Virtual PCI devices are placed at the next free slot.
   *
   * \retval 0            Success.
   * \retval -L4_EINVAL   The device is not a PCI device.
   * \retval -L4_EEXIST   The device and function number is in use already.
   * \retval -L4_ENOSPC   No free slot is available.
   */
  int add_child(std::unique_ptr<Vi::Device> &&d) override;

private:
  Vi::Pci_bridge *add_bridge(unsigned bus_num);
};

}



// -------------------------------------------------------------------
// Virtual PCI Root bridge
// -------------------------------------------------------------------

Vi::Pci_vroot::Pci_vroot() : Vi::Pci_bridge()
{
  add_feature(std::make_shared<Pci_root_feature>(this));
  _subordinate = 100;
}

Io_irq_pin::Msi_src *
Vi::Pci_vroot::find_msi_src(Msi_src_info si)
{
  if (si.query() == Msi_src_info::Query_requester_id) // exact match
    {
      Vi::Pci_dev *d = child_dev(si.bus(), si.dev(), si.fn());
      if (!d)
        return 0;
      return d->msi_src();
    }
  return 0;
}

int
Vi::Pci_vroot::cfg_read(L4::Ipc::Iostream &ios)
{
  l4_uint32_t bus;
  l4_uint32_t devfn;
  l4_uint32_t reg;
  l4_uint32_t value = 0;
  l4_uint32_t width;

  ios >> bus >> devfn >> reg >> width;
  if (!Hw::Pci::cfg_width_valid(width))
    return -L4_EINVAL;

  value = ~0U >> (32 - width);

  if (0)
    printf("vPCI root: cfg read: %02x:%02x.%1x: reg=%x w=%d\n",
           bus, devfn >> 16, devfn & 0xffff, reg, width);

  if ((devfn >> 16) >= 32 || (devfn & 0xffff) >= 8)
    {
      ios << value;
      return L4_EOK;
    }

  Vi::Pci_dev *d = child_dev(bus, (devfn >> 16), (devfn & 0xffff));

  if (!d)
    {
      ios << value;
      return L4_EOK;
    }

  int res = d->cfg_read(reg, &value, Hw::Pci::cfg_w_to_o(width));

  if (0)
    printf("  res=%d\n", res);

  if (res < 0)
    return res;

  if (0)
    printf("  value=%x\n", value);

  ios << value;
  return L4_EOK;
}

int
Vi::Pci_vroot::irq_enable(L4::Ipc::Iostream &ios)
{
  l4_uint32_t bus;
  l4_uint32_t devfn;

  ios >> bus >> devfn;

  if (0)
    printf("irq enable: %02x:%02x.%1x\n", bus, devfn >> 16, devfn & 0xffff);

  if ((devfn >> 16) >= 32 || (devfn & 0xffff) >= 8)
    {
      ios << (int)-1;
      return L4_EOK;
    }

  Vi::Pci_dev *d = child_dev(bus, devfn >> 16, devfn & 0xffff);
  if (0)
    printf("dev = %p\n", d);
  if (!d)
    {
      ios << (int)-1;
      return L4_EOK;
    }

  Vi::Pci_dev::Irq_info info;
  int res = d->irq_enable(&info);
  if (res < 0)
    {
      ios << (int)-1;
      return res;
    }

  if (0)
    printf("  irq = %d\n", info.irq);
  ios << info.irq << info.trigger << info.polarity;
  return L4_EOK;
}

int
Vi::Pci_vroot::cfg_write(L4::Ipc::Iostream &ios)
{
  l4_uint32_t bus;
  l4_uint32_t devfn;
  l4_uint32_t reg;
  l4_uint32_t value;
  l4_uint32_t width;

  ios >> bus >> devfn >> reg >> value >> width;
  if (!Hw::Pci::cfg_width_valid(width))
    return -L4_EINVAL;

  if (0)
    printf("cfg write: %02x:%02x.%1x: reg=%x w=%x v=%08x\n",
           bus, devfn >> 16, devfn & 0xffff, reg, width, value);

  if ((devfn >> 16) >= 32 || (devfn & 0xffff) >= 8)
    return L4_EOK;

  Vi::Pci_dev *d = child_dev(bus, (devfn >> 16), (devfn & 0xffff));

  if (!d)
    return L4_EOK;

  return d->cfg_write(reg, value, Hw::Pci::cfg_w_to_o(width));
}

int
Vi::Pci_vroot::rpc_add_device(l4_umword_t rights, L4::Ipc::Iostream &ios)
{
  if (!(rights & L4_CAP_FPAGE_S))
    return -L4_EPERM;

  l4vbus_device_handle_t src_handle;
  l4_uint32_t addr;
  ios >> src_handle >> addr;
  Vi::System_bus *src_bus = Vi::System_bus::rpc_get_vbus(ios);
  if (!src_bus)
    return -L4_EINVAL;

  Vi::Device *src = src_bus->dev_from_id(src_handle, -L4_ENODEV);
  Vi::Pci_dev *src_pdev = src->find_feature<Vi::Pci_dev>();
  if (!src_pdev)
    return -L4_EINVAL;

  // A virtual host bridge must be a direct child of the system bus
  Vi::System_bus *dst_bus = dynamic_cast<Vi::System_bus *>(parent());
  if (!dst_bus)
    return -L4_EINVAL;

  // The address uses the PCI bus/device/function encoding. Devices can only
  // be placed on the root bus, so the bus number must be 0.
  if (addr > 0xff)
    return -L4_EINVAL;

  unsigned dn = addr >> 3;
  unsigned fn = addr & 0x7;
  if (dn >= Bus::Devs || fn >= Dev::Fns)
    return -L4_EINVAL;

  std::unique_ptr<Device> copy;
  if (int err = dst_bus->copy_device(src, &copy); err < 0)
    return err;

  Device *d = copy.get();
  if (int err = add_child_fixed(std::move(copy), src_pdev, dn, fn); err < 0)
    return err;

  ios << d->handle();
  return L4_EOK;
}

int
Vi::Pci_vroot::Pci_root_feature::dispatch(l4_umword_t rights, l4_uint32_t func,
                                          L4::Ipc::Iostream &ios)
{
  if (l4vbus_subinterface(func) != L4VBUS_INTERFACE_PCI)
    return -L4_ENOSYS;

  switch (func)
    {
    case L4vbus_pciroot_cfg_read: return _root->cfg_read(ios);
    case L4vbus_pciroot_cfg_write: return _root->cfg_write(ios);
    case L4vbus_pciroot_cfg_irq_enable: return _root->irq_enable(ios);
    case L4vbus_pciroot_add_device: return _root->rpc_add_device(rights, ios);
    default: return -L4_ENOSYS;
    }
}


int
Vi::Pci_vroot_id::add_child(std::unique_ptr<Vi::Device> &&d)
{
  Vi::Pci_dev *vp = d->find_feature<Vi::Pci_dev>();

  // hm, also here, drop non PCI devices
  if (!vp)
    {
      d_printf(DBG_ERR, "warning: device %s is not a PCI device! Ignoring.\n",
               d->name());
      return -L4_EINVAL;
    }

  Vi::Pci_proxy_dev *proxy = dynamic_cast<Vi::Pci_proxy_dev*>(vp);
  if (!proxy)
    return Pci_bridge::add_child(std::move(d));

  unsigned dn = proxy->hwf()->device_nr() & (Bus::Devs-1);
  unsigned fn = proxy->hwf()->function_nr() & (Dev::Fns-1);
  unsigned bus_num = proxy->hwf()->bus_nr();

  if (bus_num == 0)
    // MUST be a device on the root PCI bus
    return add_child_fixed(std::move(d), vp, dn, fn);

  Vi::Pci_bridge *sw_br = find_bridge(bus_num);
  if (!sw_br)
    sw_br = add_bridge(bus_num);

  if (!sw_br)
    {
      d_printf(DBG_ERR, "error: no free PCI slot for a bridge to bus %02x.\n",
               bus_num);
      return -L4_ENOSPC;
    }

  return sw_br->add_child_fixed(std::move(d), vp, dn, fn);
}

/**
 * Add a PCI-to-PCI bridge for the secondary bus `bus_num`.
 *
 * The bridge is placed at the highest empty device slot of the root bus.
 *
 * \return The new bridge or nullptr if there is no empty device slot.
 */
Vi::Pci_bridge *
Vi::Pci_vroot_id::add_bridge(unsigned bus_num)
{
  int slot = _bus.highest_empty_slot();
  if (slot < 0)
    return nullptr;

  auto b = std::make_unique<Vi::Pci_to_pci_bridge>();
  Vi::Pci_bridge *bridge = b.get();

  b->primary(0);
  b->secondary(bus_num);
  b->subordinate(bus_num);

  _bus.add_fn_at(b->function(), slot, 0);
  Vi::Device::add_child(std::move(b));
  return bridge;
}


static Vi::Dev_factory_t<Vi::Pci_vroot> __pci_root_factory("PCI_bus");
static Vi::Dev_factory_t<Vi::Pci_vroot_id>
  __pci_root_id_factory("PCI_bus_ident");
