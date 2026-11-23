/*
 * Copyright (C) 2010-2025 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#include "pci-bridge.h"
#include "pci-caps.h"
#include "pci-driver.h"
#include <resource_provider.h>

namespace {

static inline l4_uint32_t
devfn(unsigned dev, unsigned fn)
{ return (dev << 16) | fn; }

}

void
Hw::Pci::Irq_router::dump(int indent) const
{
  printf("%*sPCI IRQ ROUTER: %s (%p)\n", indent, "", typeid(*this).name(),
         this);
}

bool
Hw::Pci::Pci_pci_bridge_irq_router_rs::request(
  Resource *parent, ::Device *pdev, std::shared_ptr<Resource> const &child,
  ::Device *cdev)
{
  bool res = false;

  Hw::Device *cd = dynamic_cast<Hw::Device*>(cdev);

  if (!cd)
    return res;

  if (pdev->parent())
    {
      child->start((child->start() + (cd->adr() >> 16)) & 3);
      res = pdev->parent()->request_child_resource(child, pdev);
      if (res)
        child->parent(parent);
    }

  return res;
}

void
Hw::Pci::Bridge::check_bus_config()
{
  auto c = config();

  // the config space address for bus config is the same in
  // type 1 and type 2
  l4_uint32_t b = c.read<l4_uint32_t>(Hw::Pci::Config::Primary);

  l4_uint8_t pb = b & 0xff;
  l4_uint8_t sb = (b >> 8) & 0xff;
  l4_uint8_t so = (b >> 16) & 0xff;

  // set internal attributes
  primary = pb;
  secondary = sb;
  subordinate = so;

  if (pb == cfg.addr().bus() && sb > cfg.addr().bus()
      && _bridge->check_bus_number(sb))
    return; // nothing to do primary and secondary bus numbers are sane.

  unsigned new_so = _bridge->alloc_bus_number();
  if (new_so == 0)
    assert (false);

  primary = cfg.addr().bus();
  secondary = new_so;
  subordinate = new_so;
  b &= 0xff000000;
  b |= static_cast<l4_uint32_t>(primary);
  b |= static_cast<l4_uint32_t>(secondary) << 8;
  b |= static_cast<l4_uint32_t>(subordinate) << 16;

  // Write Config::Primary, Config::Secondary and Config::Subordinate.
  c.write(Hw::Pci::Config::Primary, b);
}

int
Hw::Pci::Bridge::pci_enum_dma_reservations(Hw::Pci::If *dev,
                                           Hw::Pci::Dma_requester_id rid,
                                           Dma_domain_if::Resv_cb cb) const
{
  // The handling here is for all bridges *except* root bridges. The
  // Root_bridge class directly forwards the enumeration to the platform
  // adapter because most of the root bridge behaviour is imlementation
  // defined. See Hw::Pci::Root_bridge::pci_enum_dma_reservations().

  // There should be no way this could happen! But play safe...
  if (!bridge())
    return -L4_ENODEV;

  // Report applicable sibling devices or bridges if we can generate P2P
  // traffic to them.
  if (int err = enumerate_peer_dma_reservations(cb); err < 0)
    return err;

  // Does this bridge create aliases? If yes, override the DMA requester ID of
  // the downstream device for further reporting.
  Hw::Pci::Dma_requester_id alias = dma_alias();
  if (alias)
    rid = alias;

  // Pass upwards for additional memory windows or RMRRs in root bridge.
  return bridge()->pci_enum_dma_reservations(dev, rid, cb);
}

int
Hw::Pci::Bridge::enumerate_dma_src_ids(
  Hw::Dma_src_feature::Dma_src_id_cb cb) const
{
  if (auto *parent = dynamic_cast<Hw::Pci::Dev *>(parent_bridge()))
    if (int ret = parent->enumerate_dma_src_ids(cb))
      return ret;

  Hw::Pci::Dma_requester_id alias = dma_alias();
  if (!alias)
    return 0;

  l4_uint64_t si = 0;
  int ret = translate_dma_src(alias, &si);
  if (ret < 0)
    return ret;

  ret = cb(si);
  if (ret < 0)
    return ret;

  // Stop emitting DMA source IDs if the bridge takes ownership of all
  // transactions.
  return alias.is_rewrite() ? 1 : 0;
}

bool
Hw::Pci::Bridge::has_iommu(Hw::Pci::Dma_requester_id rid) const
{
  if (!bridge())
    return false;

  // Does this bridge create aliases? If yes, override the DMA requester ID of
  // the downstream device for further reporting.
  Hw::Pci::Dma_requester_id alias = dma_alias();
  if (alias)
    rid = alias;

  return bridge()->has_iommu(rid);
}

int
Hw::Pci::Bridge::enumerate_dma_reservations(Hw::Pci::Dev *,
                                            Dma_domain_if::Resv_cb) const
{
  // This should not happen. A PCI bridge itself should not be part of a vBUS.
  d_printf(DBG_ERR,
           "enumerate_dma_reservations() called for PCI bridge: unsupported!\n");
  return -L4_ENODEV;
}

void
Hw::Pci::Bridge::setup_children(Hw::Device *)
{
  auto c = config();
  if (!mmio->empty() && mmio->valid())
    {
      l4_uint32_t v = (mmio->start() >> 16) & 0xfff0;
      v |= mmio->end() & 0xfff00000;
      c.write<l4_uint32_t>(Hw::Pci::Config::Mem_base, v);
      if (0)
        printf("%08x: set mmio to %08x\n", host()->adr(), v);
      if (0)
        printf("%08x: mmio =      %08x\n", host()->adr(),
               c.read<l4_uint32_t>(Hw::Pci::Config::Mem_base));

      l4_uint16_t cmd = c.read<l4_uint16_t>(Hw::Pci::Config::Command);
      c.write<l4_uint16_t>(Hw::Pci::Config::Command,
                           cmd | Hw::Pci::Config::CC_decoders);
    }

  if (!pref_mmio->empty() && pref_mmio->valid())
    {
      l4_uint32_t v = (pref_mmio->start() >> 16) & 0xfff0;
      v |= pref_mmio->end() & 0xfff00000;
      c.write<l4_uint32_t>(Hw::Pci::Config::Pref_mem_base, v);
      if (0)
        printf("%08x: set pref mmio to %08x\n", host()->adr(), v);
    }

  enable_bus_master();

  // Enable forwarding of secondary interface SERR# assertions.
  l4_uint16_t v = c.read<l4_uint16_t>(Hw::Pci::Config::Bridge_control);
  c.write<l4_uint16_t>(Hw::Pci::Config::Bridge_control,
                       v | Hw::Pci::Config::BC_serr);
}

void
Hw::Pci::Bridge::discover_resources(Hw::Device *host)
{
  if (flags.discovered())
    return;

  auto c = config();

  l4_uint32_t v;
  l4_uint64_t s, e;

  v = c.read<l4_uint32_t>(Hw::Pci::Config::Mem_base);
  s = (v & 0xfff0) << 16;
  e = (v & 0xfff00000) | 0xfffff;

  std::shared_ptr<Resource> r =
    std::make_shared<Resource_provider>(Resource::Mmio_res
                                        | Resource::Mem_type_rw
                                        | Resource::F_can_move
                                        | Resource::F_can_resize);
  r->set_id("WIN0");
  r->alignment(0xfffff);
  if (s < e)
    r->start_end(s, e);
  else
    r->set_empty();

  if (0)
    printf("%08x: mmio = %08x\n", _host->adr(), v);
  mmio = r;
  mmio->validate();
  _host->add_resource_rq(mmio);

  r = std::make_shared<Resource_provider>(Resource::Mmio_res
                                          | Resource::Mem_type_rw
                                          | Resource::F_prefetchable
                                          | Resource::F_can_move
                                          | Resource::F_can_resize);
  r->set_id("WIN1");
  v = c.read<l4_uint32_t>(Hw::Pci::Config::Pref_mem_base);
  s = (v & 0xfff0) << 16;
  e = (v & 0xfff00000) | 0xfffff;

  if ((v & 0x0f) == 1)
    {
      r->add_flags(Resource::F_width_64bit);
      v = c.read<l4_uint32_t>(Hw::Pci::Config::Pref_mem_base_hi);
      s |= l4_uint64_t(v) << 32;
      v = c.read<l4_uint32_t>(Hw::Pci::Config::Pref_mem_limit_hi);
      e |= l4_uint64_t(v) << 32;
    }

  r->alignment(0xfffff);
  if (s < e)
    r->start_end(s, e);
  else
    r->set_empty();

  pref_mmio = r;
  r->validate();
  _host->add_resource_rq(r);

  v = c.read<l4_uint16_t>(Hw::Pci::Config::Io_base);
  s = (v & 0xf0) << 8;
  e = (v & 0xf000) | 0xfff;

  r = std::make_shared<Resource_provider>(Resource::Io_res
                                          | Resource::F_can_move
                                          | Resource::F_can_resize);
  r->set_id("WIN2");
  r->alignment(0xfff);
  if (s < e)
    r->start_end(s, e);
  else
    r->set_empty();
  io = r;
  r->validate();
  _host->add_resource_rq(r);

  Hw::Pci::Dev::discover_resources(host);
}

Hw::Pci::Dma_requester_id
Hw::Pci::Bridge::dma_alias() const
{
  // Legacy PCI bridges take ownership of DMA transactions
  return Hw::Pci::Dma_requester_id::rewrite(segment_nr(), bus_nr(), devfn());
}

int
Hw::Pci::Bridge::reserve_dma_resources(Dma_domain_if::Resv_cb const &cb) const
{
  if (!mmio->empty() && mmio->valid())
    if (int err = cb(Dma_domain_if::Resv_type::Bridge_window, mmio->start(),
                     mmio->end());
        err < 0)
      return err;

  if (!pref_mmio->empty() && pref_mmio->valid())
    if (int err = cb(Dma_domain_if::Resv_type::Bridge_window,
                     pref_mmio->start(), pref_mmio->end());
        err < 0)
      return err;

  return 0;
}

namespace Hw { namespace Pci {

class Pcie_downstream_port : public Hw::Pci::Bridge
{
private:
  /// Whether ARI forwarding is enabled for this downstream port.
  bool _ari = false;

public:
  explicit Pcie_downstream_port(Hw::Device *host, Hw::Pci::Bridge_if *bridge,
                                Hw::Pci::Config_cache const &cfg)
  : Hw::Pci::Bridge(host, bridge, cfg)
  {
  }

  /**
   * Enabled ARI forwarding for this downstream port if it supports it.
   *
   * \retval true   ARI forwarding was (already) enabled.
   * \retval false  ARI forwarding is not supported.
   */
  bool enable_ari_forwarding() override
  {
    if (_ari)
      return true;

    Hw::Pci::Cap pcie = pcie_cap();
    auto dev_caps2 = pcie.read<Hw::Pci::Pcie_cap::Dev_caps2>();
    if (dev_caps2.ari_forwarding_supported())
      {
        auto dev_ctrl2 = pcie.read<Hw::Pci::Pcie_cap::Dev_ctrl2>();
        dev_ctrl2.ari_forwarding_enable() = true;
        pcie.write(dev_ctrl2);

        _ari = true;
      }
    return _ari;
  }

  bool ari_forwarding_enabled() const override
  { return _ari; }

  void discover_devices(Hw::Device *host_bus,
                        Hw::Pci::Config_space *cfg) override
  {
    Hw::Pci::Dev *d = discover_func(host_bus, cfg, 0, 0);
    if (!d)
      return;

    // If first device has an ARI capability it tries to enable ARI forwarding
    // on the downstream port via enable_ari_forwarding() (see
    // Dev::handle_ari_cap()).
    if (ari_forwarding_enabled())
      {
        Hw::Pci::Extended_cap ari = d->find_ext_cap(Hw::Pci::Ari_cap::Id);

        // look for functions in ARI style (optimization to improve enumeration
        // performance)
        unsigned prev_func = 0;
        while (ari.Config::is_valid())
          {
            l4_uint8_t next_func =
              ari.read<Hw::Pci::Ari_cap::Caps>().next_func();
            if (!next_func)
              // In an ARI device each function must implement the ARI
              // capability (see PCI Express Base Specification Revision 6.0,
              // section 7.8.8 ARI Extended Capability).
              return;

            if (next_func <= prev_func)
              {
                // The function list must be ascending.
                d_printf(DBG_WARN,
                         "warning: malformed ARI function list at function"
                         " %u: next function %u\n", prev_func, next_func);
                return;
              }

            prev_func = next_func;
            d = discover_func(host_bus, cfg, 0, next_func);
            if (!d)
              // Should never happen with, a non-null next_func must always
              // point to a valid function.
              return;

            ari = d->find_ext_cap(Hw::Pci::Ari_cap::Id);
          }
      }
    // look for functions in PCI style
    else if (!ari_forwarding_enabled() && d->cfg.is_multi_function())
      {
        for (int function = 1; function < 8; ++function)
          discover_func(host_bus, cfg, 0, function);
      }
  }

  Hw::Pci::Dma_requester_id dma_alias() const override
  { return Hw::Pci::Dma_requester_id(); }

  int pci_enum_dma_reservations(Hw::Pci::If *dev, Hw::Pci::Dma_requester_id rid,
                                Dma_domain_if::Resv_cb cb) const override
  {
    // PCIe switches are special in that they can "reflect" traffic back
    // downstream from where the traffic came. Unless "ACS Upstream Forwarding"
    // is enabled, we need to report the whole bridge window to prevent that.
    if (!acs_upstream_fwd())
      if (int err = reserve_dma_resources(cb); err < 0)
        return err;

    return Hw::Pci::Bridge::pci_enum_dma_reservations(dev, rid, cb);
  }
};

class Pcie_upstream_port : public Hw::Pci::Bridge
{
public:
  explicit Pcie_upstream_port(Hw::Device *host, Hw::Pci::Bridge_if *bridge,
                              Hw::Pci::Config_cache const &cfg)
  : Hw::Pci::Bridge(host, bridge, cfg)
  {}

  Hw::Pci::Dma_requester_id dma_alias() const override
  { return Hw::Pci::Dma_requester_id(); }
};

class Pcie_bridge : public Hw::Pci::Bridge
{
public:
  explicit Pcie_bridge(Hw::Device *host, Hw::Pci::Bridge_if *bridge,
                       Hw::Pci::Config_cache const &cfg)
  : Hw::Pci::Bridge(host, bridge, cfg)
  {}

  Hw::Pci::Dma_requester_id dma_alias() const override
  {
    /*
     * PCIe-to-PCI(-X) bridges alias _some_ transactions with their secondary
     * bus number. See PCI Express to PCI/PCI-X Bridge Specification Revision
     * 1.0, section 2.3.
     */
    return Hw::Pci::Dma_requester_id::alias(segment_nr(), secondary, 0);
  }
};

}}

static std::shared_ptr<Hw::Pci::Bridge>
create_pci_pci_bridge(Hw::Pci::Bridge_if *bridge,
                      Hw::Pci::Config const &,
                      Hw::Pci::Config_cache const &cc,
                      Hw::Device *hw)
{
  if (cc.type() != Hw::Pci::Config::HT_pci_bridge)
    {
      d_printf(DBG_WARN,
               "ignoring PCI-PCI bridge with invalid header type: %u (%08x)\n",
               (unsigned)cc.type(), hw->adr());
      return nullptr;
    }

  std::shared_ptr<Hw::Pci::Bridge> b;
  if (cc.pcie_cap)
    {
      switch (cc.pcie_type)
        {
        case 0x4: // Root Port of PCI Express Root Complex
        case 0x6: // Downstream Port of PCI Express Switch
          b = std::make_shared<Hw::Pci::Pcie_downstream_port>(hw, bridge, cc);
          break;

        case 0x5: // Upstream Port of PCI Express Switch
          b = std::make_shared<Hw::Pci::Pcie_upstream_port>(hw, bridge, cc);
          break;

        case 0x7: // PCI Express to PCI/PCI-X bridge
          b = std::make_shared<Hw::Pci::Pcie_bridge>(hw, bridge, cc);
          break;

        default:
          // all other ids are either no busses or
          // legacy PCI/PCI-X busses
          b = std::make_shared<Hw::Pci::Bridge>(hw, bridge, cc);
          break;
        }
    }
  else
    b = std::make_shared<Hw::Pci::Bridge>(hw, bridge, cc);

  b->check_bus_config();
  hw->set_name_if_empty("PCI-to-PCI bridge");
  return b;
}

static std::shared_ptr<Hw::Pci::Dev>
create_pci_bridge(Hw::Pci::Bridge_if *bridge,
                  Hw::Pci::Config const &cfg,
                  Hw::Pci::Config_cache const &cc,
                  Hw::Device *hw)
{
  switch (cc.sub_class())
    {
    case 0x4: return create_pci_pci_bridge(bridge, cfg, cc, hw);
    case 0x7:
      d_printf(DBG_WARN, "ignoring CardBus bridge: %08x\n", hw->adr());
      return nullptr;
    default:
      if (cc.type() != Hw::Pci::Config::HT_normal)
        {
          d_printf(DBG_WARN,
                   "ignoring PCI bridge with invalid header type: %u (%08x)\n",
                   (unsigned)cc.type(), hw->adr());
          return nullptr;
        }

      hw->set_name_if_empty("PCI device");
      return std::make_shared<Hw::Pci::Dev>(hw, bridge, cc);
    }
}

void
Hw::Pci::Bridge_base::discover_device(Hw::Device *host_bus,
                                      Hw::Pci::Config_space *cfg, int devnum)
{
  Hw::Pci::Dev *d = discover_func(host_bus, cfg, devnum, 0);
  if (!d)
    return;

  // look for functions in PCI style
  if (d->cfg.is_multi_function())
    for (int function = 1; function < 8; ++function)
      discover_func(host_bus, cfg, devnum, function);
}

Hw::Pci::Dev *
Hw::Pci::Bridge_base::discover_func(Hw::Device *host_bus,
                                    Hw::Pci::Config_space *cfg,
                                    int device, int function)
{
  Hw::Pci::Config config(Hw::Pci::Cfg_addr(secondary, device, function, 0),
                         cfg);

  l4_uint32_t vendor = config.read<l4_uint32_t>(Hw::Pci::Config::Vendor);
  if ((vendor & 0xffff) == 0xffff)
    return nullptr;

#if 0
  // alex: hack disable serial IO cards for user apps
  if ((_class >> 16) == 0x0700)
    continue;
  // alex: hack end
#endif

  Hw::Device *child = host_bus->get_child_dev_adr(devfn(device, function), true);

  // skip device if we already were here
  if (Hw::Pci::Dev *dev = child->find_feature<Hw::Pci::Dev>())
    return dev;

  Hw::Pci::Config_cache cc;
  cc.fill(vendor, config);

  std::shared_ptr<Hw::Pci::Dev> d;
  if (cc.base_class() == 0x6) // bridge
    {
      d = create_pci_bridge(this, config, cc, child);
      if (!d)
        return nullptr;
    }
  else
    {
      child->set_name_if_empty("PCI device");
      d = std::make_shared<Hw::Pci::Dev>(child, this, cc);
    }

  child->add_feature(d);

  // discover the resources of the new PCI device
  // NOTE: we do this here to have all child resources discovered and
  // requested before the call to allocate_pending_resources in
  // hw_device.cc which can then recursively try to allocate resources
  // that were not preset
  d->discover_resources(child);

  Hw::Pci::Driver *drv = Hw::Pci::Driver::find(d.get());
  if (drv)
    drv->probe(d.get());

  // go down the PCI hierarchy recursively,
  // to assign bus numbers (if not yet assigned) the right way
  d->discover_bus(child);

  return d.get();
}

void
Hw::Pci::Bridge_base::discover_bus(Hw::Device *host, Hw::Pci::Config_space *cfg)
{
  if (!host->resources()->find_if(Resource::is_irq_provider_s))
    {
      auto r = std::make_shared<
        Hw::Pci::Irq_router_res<Hw::Pci::Pci_pci_bridge_irq_router_rs>>();
      r->set_id("IRQR");
      host->add_resource_rq(r);
    }

  discover_devices(host, cfg);
}

void
Hw::Pci::Bridge_base::discover_devices(Hw::Device *host,
                                       Hw::Pci::Config_space *cfg)
{
  for (int device = 0; device <= 31; ++device)
    discover_device(host, cfg, device);
}

void
Hw::Pci::Bridge_base::dump(int) const
{
#if 0
  printf("PCI bus type: %d: ", bus_type);
  "bridge %04x:%02x:%02x.%x\n",
         b->secondary, 0, b->parent() ? (int)static_cast<Hw::Pci::Bus*>(b->parent())->secondary : 0,
         b->adr() >> 16, b->adr() & 0xffff);
#endif
#if 0
  //dump_res_rec(resources(), 0);

  for (iterator c = begin(0); c != end(); ++c)
    c->dump();
#endif
};

