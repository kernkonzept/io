/*
 * Copyright (C) 2010-2025 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "pci-dev.h"

#include "main.h"
#include "cfg.h"
#include "pci-caps.h"
// -----

// for the printf in discover_pci_caps
#include <cstdio>
#include <algorithm>

#ifdef CONFIG_L4IO_PCIID_DB
# include "pciids.h"
#endif

void
Hw::Pci::Config_cache::_discover_pci_caps(Hw::Pci::Config const &c)
{
  if (!cap_list)
    return;

  l4_uint8_t cap_ptr = c.read<l4_uint8_t>(cap_list) & ~0x3;
  for (unsigned ttl = Cap_list_ttl; cap_ptr; --ttl)
    {
      if (!ttl)
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: too many PCI capabilities,"
                             " list is probably circular\n",
                   c.addr().bus(), c.addr().dev(), c.addr().fn());
          return;
        }

      l4_uint16_t cl = c.read<l4_uint16_t>(cap_ptr);
      l4_uint8_t id  = cl & 0xff;

      switch (id)
        {
        case Hw::Pci::Cap::Pm:
          pm_cap = cap_ptr;
          break;

        case Hw::Pci::Cap::Pcie:
          pcie_cap = cap_ptr;
          pcie_type =
            (c + pcie_cap).read<Hw::Pci::Pcie_cap::Caps>().port_type();
          break;

        default:
          break;
        }

      cap_ptr = (cl >> 8) & 0xfc;
    }
}


void
Hw::Pci::Config_cache::fill(l4_uint32_t _vendor_device,
                            Hw::Pci::Config const &c)
{
  *static_cast<Hw::Pci::Config *>(this) = c;
  vendor_device = _vendor_device;

  cls_rev    = c.read<l4_uint32_t>(Hw::Pci::Config::Class_rev);
  hdr_type   = c.read<l4_uint8_t>(Hw::Pci::Config::Header_type);

  switch (type())
    {
    case Hw::Pci::Config::HT_normal:
      subsys_ids = c.read<l4_uint32_t>(Hw::Pci::Config::Subsys_vendor);
      cap_list = Hw::Pci::Config::Capability_ptr;
      break;

    case Hw::Pci::Config::HT_pci_bridge:
      cap_list = Hw::Pci::Config::Capability_ptr;
      break;

    case Hw::Pci::Config::HT_cardbus_bridge:
      subsys_ids = c.read<l4_uint32_t>(Hw::Pci::Config::Cb_subsystem_vendor);
      cap_list = Hw::Pci::Config::Cb_capability_ptr;
      break;
    }

  l4_uint16_t status = c.read<l4_uint16_t>(Hw::Pci::Config::Status);

  if (!(status & Hw::Pci::Config::CS_cap_list))
    cap_list = 0; // no PCI caps if this bit is zero...

  irq_pin    = c.read<l4_uint8_t>(Hw::Pci::Config::Irq_pin);
  _discover_pci_caps(c);
}


l4_uint32_t
Hw::Pci::Dev::vendor_device_ids() const
{ return cfg.vendor_device; }

l4_uint32_t
Hw::Pci::Dev::class_rev() const
{ return cfg.cls_rev; }

l4_uint32_t
Hw::Pci::Dev::subsys_vendor_ids() const
{ return cfg.subsys_ids; }

unsigned
Hw::Pci::Dev::bus_nr() const
{ return cfg.addr().bus(); }

int
Hw::Pci::Dev::enumerate_dma_src_ids(Hw::Dma_src_feature::Dma_src_id_cb cb) const
{
  if (!_bridge)
    return 0;

  // Look at upstream bridges first. Failures (ret < 0) or rewrites (ret > 0)
  // will stop iteration.
  if (auto *parent_dma = dynamic_cast<Hw::Pci::Dev*>(_bridge))
    if (int ret = parent_dma->enumerate_dma_src_ids(cb))
      return ret;

  for (unsigned i = 0; i < (1u << _phantomfn_bits); ++i)
    {
      l4_uint64_t si = 0;
      int ret = _bridge->translate_dma_src(
        Hw::Pci::Dma_requester_id::source(
          segment_nr(), bus_nr(), devfn() | (i << (3 - _phantomfn_bits))),
        &si);
      if (ret < 0)
        return ret;

      ret = cb(si);
      if (ret < 0)
        return ret;
    }

  return 0;
}

bool
Hw::Pci::Dev::has_iommu() const
{
  if (!_bridge)
    return false;

  // Don't care about phantom functions (see enumerate_dma_src_ids()). We can
  // safely assume that either all functions are connected to the IOMMU or none.
  return _bridge->has_iommu(
    Hw::Pci::Dma_requester_id::source(segment_nr(), bus_nr(), devfn()));
}

int
Hw::Pci::Dev::enumerate_dma_reservations(Hw::Pci::Dev *dev,
                                         Dma_domain_if::Resv_cb cb) const
{
  // There are no constraints related to devices themselves. They all come from
  // the PCI(e) topology (to prevent peer-to-peer traffic), the IOMMU itself
  // (min/max DMA address) or firmware declared reserved memory regions. So we
  // absolutely must be a device behind a (root) bridge...
  if (!_bridge)
    return -L4_ENODEV;

  if (int err = enumerate_peer_dma_reservations(cb); err < 0)
    return err;

  // Pass upwards for additional memory windows or RMRRs in root bridge.
  auto src = Hw::Pci::Dma_requester_id::source(segment_nr(), bus_nr(), devfn());
  return _bridge->pci_enum_dma_reservations(dev, src, cb);
}

/**
 * Report resources of other sibling bridges/devices/functions if "ACS P2P
 * Request Redirect" is not enabled.
 *
 * There are the following cases that are significant:
 *
 *  * Sibling PCIe downstream ports. Unless "ACS P2P Request Redirect" and "ACS
 *    P2P Completion Redirect" are enabled, a PCIe switch will route the
 *    requests directly to matching downstream ports.
 *  * Other devices/bridges on a legacy PCI bus. As a shared bus, all devices
 *    will see transactions and acknowledge them if they match their BARs.
 *  * SR-IOV virtual functions. They are allowed to talk to each other,
 *    unless ACS request redirect is enabled. They are visible as sibling
 *    PCIe devices.
 *  * Other functions of a multi-function device. Except for SR-IOV virtual
 *    functions and RCiEP devices, this is the only case where we'll ever see
 *    sibling devices on PCIe. The reason for this is that PCIe has a
 *    point-to-point tree topology, thus a single-function device will never
 *    see any siblings.
 *
 * Thus, we just have to scan for sibling PCI(e) devices. If we find any,
 * reserve their resources.
 */
int
Hw::Pci::Dev::enumerate_peer_dma_reservations(Dma_domain_if::Resv_cb cb) const
{
  if (acs_p2p_redirect())
    return 0;

  Hw::Device *myself = host();
  bool on_root_bridge = bridge()->is_root_bridge();
  for (Hw::Device *i = myself->parent()->children(); i; i = i->next())
    {
      // PCI(e) functions never talk to themselves. So DMA accesses for
      // regions that fall into the device BARs will always hit the bridge.
      if (i == myself)
        continue;

      Hw::Pci::Dev *sibling = i->find_feature<Hw::Pci::Dev>();
      if (!sibling)
        continue;

      // Devices on the root bridge are handled specially. Linux (and we
      // as well) assume that there is no P2P traffic between devices on the
      // root bridge. Multi-function devices could still have internal traffic,
      // though.
      //
      // This is technically wrong for PCI root bridges. But as a platform with
      // legacy PCI is not expected to sport an IOMMU, the reporting would be
      // pointless, though.
      //
      // SR-IOV devices will be below a PCIe root/downstream port. So we are
      // guaranteed to not skip them.
      if (on_root_bridge && device_nr() != sibling->device_nr())
        continue;

      // This sibling seems to be reachable from this device. Report it...
      if (int err = sibling->reserve_dma_resources(cb); err < 0)
        return err;
    }

  return 0;
}

int
Hw::Pci::Dev::reserve_dma_resources(Dma_domain_if::Resv_cb const &cb) const
{
  // Report all MMIO resources of the device. This includes all BARs and
  // potentially the expansion ROM.
  for (auto const &r : *_host->resources())
    if (r->type() == Resource::Mmio_res)
      if (int err = cb(Dma_domain_if::Resv_type::Device_mmio, r->start(),
                       r->end());
          err < 0)
        return err;

  return 0;
}

l4_uint32_t
Hw::Pci::Dev::checked_cmd_read()
{
  l4_uint32_t cs = config().read<l4_uint32_t>(Hw::Pci::Config::Command);
  if (_transp_msi)
    return _transp_msi->filter_cmd_read(cs);

  return cs;
}

l4_uint16_t
Hw::Pci::Dev::checked_cmd_write(l4_uint16_t mask, l4_uint16_t cmd)
{
  l4_uint16_t ocmd = config().read<l4_uint16_t>(Hw::Pci::Config::Command);
  l4_uint16_t ncmd = (ocmd & ~mask) | (cmd & mask);

  if (_transp_msi)
    ncmd = _transp_msi->filter_cmd_write(ncmd, ocmd);

  if (ncmd == ocmd)
    return ocmd;

  unsigned decoders = ncmd & ~ocmd & Hw::Pci::Config::CC_decoders;
  unsigned failed_decoders = decoders & ~recheck_bars(decoders);
  if (failed_decoders)
    {
      d_printf(DBG_WARN, "warning: could not set bars, disable decoders\n");
      ncmd &= ~failed_decoders;
    }

  config().write<l4_uint16_t>(Hw::Pci::Config::Command, ncmd);
  return ncmd;
}

l4_uint32_t
Hw::Pci::Dev::recheck_bars(unsigned enable_decoders)
{
  if (!enable_decoders)
    return 0;

  auto c = config();

  unsigned next_bar;
  for (unsigned i = 0; i < 6; i += next_bar)
    {
      l4_uint32_t const bar_addr = Hw::Pci::Config::Bar_0 + i * 4;
      l4_uint32_t bar = c.read<l4_uint32_t>(bar_addr);
      bool const is_io_bar = bar & 1;
      bool const is_64bit  = (bar & 0x7) == 0x4;
      next_bar = is_64bit ? 2 : 1;
      unsigned const decoder = is_io_bar ? Hw::Pci::Config::CC_io
                                         : Hw::Pci::Config::CC_mem;
      l4_uint32_t const mask = is_io_bar ? l4_uint32_t(~3) : l4_uint32_t(~0xf);

      Resource *r = _bars[i].get();

      if (!r)
        continue;

      // the address of an EA BAR is fixed, its BAR register is unused
      if (is_ea_bar(i))
        {
          if (r->disabled())
            enable_decoders &= ~Hw::Pci::Config::CC_mem;
          continue;
        }

      if ((bar & 2)
          || (is_io_bar && r->type() != Resource::Io_res)
          || (!is_io_bar && r->type() != Resource::Mmio_res))
        {
          // invalid BAR, the device is in a broken state, so disable
          // all decoders
          enable_decoders &= ~Hw::Pci::Config::CC_decoders;
          // skip the other BARs as decoders would be disabled
          // anyways
          break;
        }

      if (r->disabled())
        {
          // there are resource conflicts, we do not allow to enable them
          enable_decoders &= ~decoder;
          continue;
        }

      l4_uint64_t addr = 0;
      if (is_64bit)
        {
          addr = c.read<l4_uint32_t>(bar_addr + 4);
          addr <<= 32;
        }

      addr |= bar & mask;

      if (r->start() == addr)
        continue; // everything is fine

      addr = r->start();
      if (is_64bit)
        {
          c.write<l4_uint32_t>(bar_addr + 4, addr >> 32);
          if (c.read<l4_uint32_t>(bar_addr + 4) != addr >> 32)
            {
              d_printf(DBG_ERR, "error: PCI BAR refused write: bar=%d\n", i);
              enable_decoders &= ~decoder;
              continue;
            }
        }

      bar = (bar & ~mask) | (addr & mask);

      c.write(bar_addr, bar);
      if (c.read<l4_uint32_t>(bar_addr) != bar)
        {
          d_printf(DBG_ERR, "error: PCI BAR refused write: bar=%d\n", i);
          enable_decoders &= ~decoder;
        }
    }

  if (!enable_decoders)
    {
      d_printf(DBG_ERR, "error: PCI BARs could not be set correctly, need to disable decoders: %x\n",
               enable_decoders);
    }

  return enable_decoders;
}

bool
Hw::Pci::Dev::enable_rom()
{
  if (!_rom || _rom->disabled())
    return false;

  auto c = config();

  l4_uint32_t r = c.read<l4_uint32_t>(Hw::Pci::Config::Rom_address);

  // ROM always enabled
  if (r & 1)
    return true;

  // No rom at all
  if (r & 2)
    return false;

  l4_uint32_t rom = _rom->start();
  if ((r & ~0x3ffUL) == rom)
    return true;

  r = rom | 1;
  c.write(Hw::Pci::Config::Rom_address, r);
  return c.read<l4_uint32_t>(Hw::Pci::Config::Rom_address) == r;
}

unsigned
Hw::Pci::Dev::disable_decoders()
{
  auto c = config();
  // disable decoders, and mask IRQs
  l4_uint16_t v = c.read<l4_uint16_t>(Hw::Pci::Config::Command);
  c.write<l4_uint16_t>(Hw::Pci::Config::Command,
                       (v & ~Hw::Pci::Config::CC_decoders)
                       | Hw::Pci::Config::CC_int_disable);
  return v & 0xff;
}

void
Hw::Pci::Dev::restore_decoders(l4_uint16_t cmd)
{
  config().write(Hw::Pci::Config::Command, cmd);
}

Hw::Pci::Cap
Hw::Pci::Dev::find_pci_cap(unsigned char id)
{
  l4_uint32_t cap_ptr;

  switch (cfg.type())
    {
    case Hw::Pci::Config::HT_normal:
    case Hw::Pci::Config::HT_pci_bridge:
      cap_ptr = Hw::Pci::Config::Capability_ptr;
      break;
    case Hw::Pci::Config::HT_cardbus_bridge:
      cap_ptr = Hw::Pci::Config::Cb_capability_ptr;
      break;
    default:
      d_printf(DBG_WARN, "warning: %s: unknown hdr_type: %u\n",
                         __func__, cfg.type());
      return Hw::Pci::Cap();
    }

  l4_uint8_t o = config().read<l4_uint8_t>(cap_ptr);
  if (o == 0)
    return Hw::Pci::Cap();

  unsigned ttl = Cap_list_ttl;
  for (Hw::Pci::Cap c = config(o); c.is_valid() && ttl; c = c.next(), --ttl)
    if (c.id() == id)
      return c;

  return Hw::Pci::Cap();
}

Hw::Pci::Extended_cap
Hw::Pci::Dev::find_ext_cap(unsigned id)
{
  if (!is_pcie())
    return Hw::Pci::Extended_cap();

  l4_uint16_t offset = 0x100;
  for (unsigned ttl = Ext_cap_list_ttl;; --ttl)
    {
      if (!ttl)
        return Hw::Pci::Extended_cap();

      Hw::Pci::Extended_cap cap = config(offset);

      if (!cap.is_valid())
        return Hw::Pci::Extended_cap();

      if (cap.id() == id)
        return cap;

      l4_uint16_t next = cap.next();
      if (next < Cfg_space_size_pci)
        return Hw::Pci::Extended_cap();

      offset = next;
    }
}

int
Hw::Pci::Dev::discover_bar(int bar)
{
  Hw::Pci::Cfg_bar c = config(Hw::Pci::Config::Bar_0 + bar * 4);

  _bars[bar] = nullptr;
  l4_uint16_t cmd = disable_decoders();
  bool valid = c.parse();
  restore_decoders(cmd);

  if (!valid) // skip invalid (empty) BAR
    return bar + 1;

  unsigned io_flags =  Resource::Io_res
                     | Resource::F_size_aligned
                     | Resource::F_hierarchical
                     | Resource::F_can_move;

  unsigned mem_flags =  Resource::Mmio_res
                       | Resource::Mem_type_rw
                       | Resource::F_size_aligned
                       | Resource::F_hierarchical
                       | Resource::F_can_move;

  std::shared_ptr<Resource> res;
  switch (c.type())
    {
    case Hw::Pci::Cfg_bar::T_mmio:
      res = std::make_shared<Resource>(mem_flags);
      // set ID to 'BARx', x == bar
      res->set_id(0x00524142 + (((l4_uint32_t)('0' + bar)) << 24));
      _bars[bar] = res;

      if (c.is_64bit())
        {
          res->add_flags(Resource::F_width_64bit);
          _bars[++bar] = nullptr;
        }

      if (c.is_prefetchable())
        res->add_flags(Resource::F_prefetchable);

      res->start_size(c.base(), c.size());
      break;
    case Hw::Pci::Cfg_bar::T_io:
      res = std::make_shared<Resource>(io_flags);
      // set ID to 'BARx', x == bar
      res->set_id(0x00524142 + (((l4_uint32_t)('0' + bar)) << 24));

      _bars[bar] = res;
      res->start_size(c.base(), c.size());
    }

  res->validate();
  _host->add_resource_rq(res);
  return bar + 1;
}

/*
 * Add the BARs of the Enhanced Allocation capability. Their addresses are
 * fixed, the BAR registers of such a function read as zero.
 */
void
Hw::Pci::Dev::discover_ea_bars()
{
  Hw::Pci::Cap ea = find_pci_cap(Hw::Pci::Cap::Ea);
  if (!ea.is_valid())
    return;

  unsigned nbars = cfg.nbars();
  unsigned num = ea.read<l4_uint8_t>(2) & 0x3f;
  // a type 1 header has one more register before the entries
  unsigned ofs = cfg.type() == 0 ? 4 : 8;
  for (unsigned i = 0; i < num; ++i)
    {
      Ea_cap::Entry e0{ea.read<l4_uint32_t>(ofs)};
      unsigned entry = ofs + 4;
      ofs = entry + e0.entry_size() * 4;

      unsigned bei = e0.bei();
      unsigned prop = e0.prop();
      // The primary property codes 0x08 to 0xfc are reserved, the entry then
      // gives the property in the secondary property code.
      if (prop > Ea_cap::Prop_bridge_io && prop < Ea_cap::Prop_mem_unavail)
        prop = e0.prop2();

      if (!e0.enable())
        continue;

      // only BAR0-5 of memory type are supported
      if (bei >= nbars || (prop != Ea_cap::Prop_mem && prop != Ea_cap::Prop_mem_pf))
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: unsupported EA entry: "
                   "BEI %u, property 0x%02x\n", bus_nr(), device_nr(),
                   function_nr(), bei, prop);
          continue;
        }

      if (bar_used(bei))
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: EA BAR%u is already "
                   "in use\n", bus_nr(), device_nr(), function_nr(), bei);
          continue;
        }

      l4_uint32_t base = ea.read<l4_uint32_t>(entry);
      l4_uint32_t max = ea.read<l4_uint32_t>(entry + 4);
      l4_uint64_t start = base & ~3U;
      l4_uint64_t size = max | 3U;
      entry += 8;
      if (base & Ea_cap::Is_64)
        {
          start |= l4_uint64_t(ea.read<l4_uint32_t>(entry)) << 32;
          entry += 4;
        }
      if (max & Ea_cap::Is_64)
        {
          size |= l4_uint64_t(ea.read<l4_uint32_t>(entry)) << 32;
          entry += 4;
        }
      size += 1;

      if (entry > ofs || start + size <= start)
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: malformed EA entry for "
                   "BAR%u\n", bus_nr(), device_nr(), function_nr(), bei);
          continue;
        }

      unsigned flags =  Resource::Mmio_res
                      | Resource::Mem_type_rw
                      | Resource::F_size_aligned
                      | Resource::F_hierarchical;
      if (prop == Ea_cap::Prop_mem_pf)
        flags |= Resource::F_prefetchable;

      /*
       * The 64-bit flags of base and max only tell the layout of the entry.
       * The virtual BAR is 64-bit if the address does not fit into 32 bits,
       * it then also takes the next BAR for its upper half.
       */
      bool is_64bit = start + size > 0x100000000ULL;
      if (is_64bit)
        {
          if (bei + 1 >= nbars || bar_used(bei + 1))
            {
              d_printf(DBG_WARN, "warning: %02x:%02x.%x: no BAR left for the "
                       "upper half of the 64-bit EA BAR%u\n", bus_nr(),
                       device_nr(), function_nr(), bei);
              continue;
            }
          flags |= Resource::F_width_64bit;
        }

      // a virtual BAR needs a size-aligned power of two
      if ((size & (size - 1)) || (start & (size - 1)))
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: EA BAR%u 0x%llx size "
                   "0x%llx is not a size-aligned power of two\n", bus_nr(),
                   device_nr(), function_nr(), bei, start, size);
          flags |= Resource::F_disabled;
        }

      auto res = std::make_shared<Resource>(flags);
      // set ID to 'BARx', x == bar
      res->set_id(0x00524142 + (l4_uint32_t{'0' + bei} << 24));
      res->start_size(start, size);
      res->validate();
      _bars[bei] = res;
      _ea_bars |= 1U << bei;
      if (is_64bit)
        _ea_bars |= 1U << (bei + 1);
      _host->add_resource_rq(res);

      // the address is fixed, so the parent bridge must contain the BAR
      if (!res->disabled() && !res->parent())
        {
          d_printf(DBG_WARN, "warning: %02x:%02x.%x: EA BAR%u is outside of "
                   "the parent window\n", bus_nr(), device_nr(),
                   function_nr(), bei);
          res->disable();
        }
    }
}

void
Hw::Pci::Dev::discover_expansion_rom()
{
  l4_uint32_t v, x;
  unsigned rom_register =
    (cfg.type() == Hw::Pci::Config::HT_normal) ? 12 * 4 : 14 * 4;

  auto c = config();

  v = c.read<l4_uint32_t>(rom_register);

  if (v == 0xffffffff)
    return; // no expansion ROM

  l4_uint16_t cmd = disable_decoders();
  c.write<l4_uint32_t>(rom_register, ~0x7ffU);
  x = c.read<l4_uint32_t>(rom_register);
  // write value back and disable expansion ROM
  c.write<l4_uint32_t>(rom_register, v & ~0x1);
  restore_decoders(cmd);

  v &= ~0x7ff;

  if (!x)
    return; // no expansion ROM

  x &= ~0x7ff;

  if (0)
    printf("ROM %08x: %08x %08x\n", _host->adr(), x, v);

  int s;
  for (s = 2; s < 32; ++s)
    if ((x >> s) & 1)
      break;

  unsigned flags = Resource::Mmio_res | Resource::Mem_type_rw
                   | Resource::F_size_aligned | Resource::F_rom
                   | Resource::F_prefetchable | Resource::F_can_move;
  auto res = std::make_shared<Resource>(flags);
  res->set_id("ROM");

  if (Io_config::cfg->expansion_rom(host()))
    _rom = res;

  res->start_size(v & ~3, 1 << s);
  res->validate();
  _host->add_resource_rq(res);
}

void
Hw::Pci::Dev::handle_ext_cap(unsigned char id, Ext_cap_handler handler)
{
  auto cap = find_ext_cap(id);
  if (cap.is_valid())
    handler(this, cap);
}

void
Hw::Pci::Dev::discover_pcie_caps()
{
  handle_ext_cap(Hw::Pci::Ari_cap::Id, Hw::Pci::Dev::handle_ari_cap);
#ifdef CONFIG_L4IO_PCI_SRIOV
  // Before handling SR-IOV, first the ARI cap must have been handled, as SR-IOV
  // depends on ARI forwarding being configured.
  // SR-IOV is only enabled for devices explicitly listed via --enable-sriov.
  auto const &whitelist = Io_config::cfg->sriov_whitelist();
  Whitelisted_sriov_device const dev(cfg.vendor(), cfg.device());
  if (std::find(whitelist.begin(), whitelist.end(), dev) != whitelist.end())
    {
      d_printf(DBG_INFO, "Handling SR-IOV cap for %04x:%04x\n",
               cfg.vendor(), cfg.device());
      handle_ext_cap(Hw::Pci::Sr_iov_cap::Id, Hw::Pci::Dev::handle_sriov_cap);
    }
  else
    d_printf(DBG_DEBUG, "Ignoring SR-IOV cap for %04x:%04x\n",
             cfg.vendor(), cfg.device());
#endif
  handle_ext_cap(Hw::Pci::Acs_cap::Id, Hw::Pci::Dev::handle_acs_cap);
}

void
Hw::Pci::Dev::discover_pci_caps()
{
  auto c = config();
    {
      l4_uint16_t status = c.read<l4_uint16_t>(Hw::Pci::Config::Status);
      if (!(status & Hw::Pci::Config::CS_cap_list))
        return;
    }

  l4_uint32_t cap_ptr = c.read<l4_uint8_t>(Hw::Pci::Config::Capability_ptr);
  cap_ptr &= ~0x3;
  unsigned ttl = Cap_list_ttl;
  for (; cap_ptr && ttl; cap_ptr = c.read<l4_uint8_t>(cap_ptr + 1) & ~0x3, --ttl)
    {
      l4_uint32_t id = c.read<l4_uint8_t>(cap_ptr);
      if (0)
        printf("  PCI-cap: ptr: %x -> %x %s %s\n", cap_ptr, id,
               Io_config::cfg->transparent_msi(host()) ? "yes" : "no",
               system_icu()->info.supports_msi() ? "yes" : "no" );
      switch (id)
        {
        case Hw::Pci::Cap::Msi:
          parse_msi_cap(cfg_addr(cap_ptr));
          break;
        case Hw::Pci::Cap::Pcie:
          {
            l4_uint32_t v = c.read<l4_uint32_t>(cap_ptr + 4);
            _phantomfn_bits = (v >> 3) & 3;
            break;
          }
        default:
          break;
        }
    }
}

void
Hw::Pci::Dev::discover_resources(Hw::Device *host)
{
  if (flags.discovered())
    return;

  if (0)
    printf("survey ... %x.%x\n", cfg.addr().bus(), host->adr());

  if (cfg.irq_pin)
    {
      auto r = std::make_shared<Resource>(Resource::Irq_res
                                          | Resource::F_relative
                                          | Resource::F_hierarchical,
                                          cfg.irq_pin - 1, cfg.irq_pin - 1);
      r->set_id("PIN");
      host->add_resource_rq(r);
    }

  int bars = cfg.nbars();

  for (int bar = 0; bar < bars;)
    bar = discover_bar(bar);

  discover_ea_bars();
  discover_expansion_rom();
  discover_pci_caps();

  Hw::Pci::Cap pcie = find_pci_cap(Hw::Pci::Cap::Pcie);
  if (pcie.is_valid())
      discover_pcie_caps();

  if (!host->dma_domain())
    host->parent()->dma_domain_for(host);

  flags.discovered() = true;
}

void
Hw::Pci::Dev::setup(Hw::Device *)
{
  auto c = config();
  unsigned decoders_to_enable = 0;
  // decoders of BARs that could not be set up
  unsigned decoders_failed = 0;
  for (unsigned i = 0; i < sizeof(_bars)/sizeof(_bars[0]); ++i)
    {
      Resource *r = bar(i);
      if (!r)
        continue;

      if (r->empty())
        continue;

      if (is_ea_bar(i))
        {
          if (r->disabled())
            decoders_failed |= Hw::Pci::Config::CC_mem;
          else
            decoders_to_enable |= Hw::Pci::Config::CC_mem;
          continue;
        }

      int reg = Hw::Pci::Config::Bar_0 + i * 4;
      l4_uint64_t s = r->start();
      l4_uint16_t cmd = disable_decoders();
      c.write<l4_uint32_t>(reg, s);
      if (r->is_64bit())
        {
          c.write<l4_uint32_t>(reg + 4, s >> 32);
          ++i;
        }
      restore_decoders(cmd);


      l4_uint32_t v = c.read<l4_uint32_t>(reg);
      l4_uint32_t mask = (r->type() == Resource::Io_res) ? ~0x3 : ~0xf;
      unsigned decoder = (r->type() == Resource::Io_res)
                         ? Hw::Pci::Config::CC_io : Hw::Pci::Config::CC_mem;
      if (l4_uint32_t(v & mask) == l4_uint32_t(s & 0xffffffff))
        decoders_to_enable |= decoder;
      else
        {
          decoders_failed |= decoder;
          d_printf(DBG_ERR, "ERROR: could not set PCI BAR %d\n", i);
        }

      if (0)
        printf("%02x:%02x.%x: set BAR[%d] to %08x\n",
               bus_nr(), device_nr(), function_nr(), i, v);
    }

  decoders_to_enable &= ~decoders_failed;
  if (decoders_to_enable)
    {
      l4_uint16_t v = c.read<l4_uint16_t>(Hw::Pci::Config::Command);
      if ((v & decoders_to_enable) != decoders_to_enable)
        {
          v = (v & ~Hw::Pci::Config::CC_decoders) | decoders_to_enable;
          c.write<l4_uint16_t>(Hw::Pci::Config::Command, v);
        }
    }
}

void
Hw::Pci::Dev::pm_save_state(Hw::Device *)
{
  _saved_state.save(this);
  flags.state_saved() = true;
}

void
Hw::Pci::Dev::pm_restore_state(Hw::Device *)
{
  if (flags.state_saved())
    {
      _saved_state.restore(this);
      flags.state_saved() = false;
    }
}

bool
Hw::Pci::Dev::match_cid(cxx::String const &_cid) const
{
  cxx::String const prefix("PCI/");
  cxx::String cid(_cid);
  if (!cid.starts_with(prefix))
    return false;

  cid = cid.substr(prefix.len());
  cxx::String::Index n;
  for (; cid.len() > 0; cid = cid.substr(n + 1))
    {
      n = cid.find("&");
      cxx::String tok = cid.head(n);
      if (tok.empty())
        continue;

      if (tok.starts_with("CC_"))
        {
          tok = tok.substr(3);
          if (tok.len() < 2)
            return false;

          l4_uint32_t _csr;
          int l = tok.from_hex(&_csr);
          if (l < 0 || l > 6 || l % 2)
            return false;

          if ((cfg.cls_rev >> (8 + (6-l) * 4)) == _csr)
            continue;
          else
            return false;
        }
      else if (tok.starts_with("REV_"))
        {
          tok = tok.substr(4);
          unsigned char r;
          if (tok.len() != 2 || tok.from_hex(&r) != 2)
            return false;

          if (r != (cfg.cls_rev & 0xff))
            return false;
        }
      else if (tok.starts_with("VEN_"))
        {
          tok = tok.substr(4);
          l4_uint32_t v;
          if (tok.len() != 4 || tok.from_hex(&v) != 4)
            return false;

          if ((cfg.vendor_device & 0xffff) != v)
            return false;
        }
      else if (tok.starts_with("DEV_"))
        {
          tok = tok.substr(4);
          l4_uint32_t d;
          if (tok.len() != 4 || tok.from_hex(&d) != 4)
            return false;

          if (((cfg.vendor_device >> 16) & 0xffff) != d)
            return false;
        }
      else if (tok.starts_with("SUBSYS_"))
        {
          l4_uint32_t s;
          tok = tok.substr(7);
          if (tok.len() != 8 || tok.from_hex(&s) != 8)
            return false;
          if (cfg.subsys_ids != s)
            return false;
        }
      else if (tok.starts_with("ADR_"))
        {
          cxx::String adr = tok.substr(4);
          l4_uint32_t segment, bus, device, function;

          for (;;)
            {
              unsigned l;

              l = adr.from_hex(&segment);
              if (l == 0)
                break;

              adr = adr.substr(l);
              if (*adr.start() != ':')
                break;

              adr = adr.substr(1);
              l = adr.from_hex(&bus);
              if (l == 0)
                break;

              adr = adr.substr(l);
              if (*adr.start() != ':')
                break;

              adr = adr.substr(1);
              l = adr.from_hex(&device);
              if (l == 0)
                break;

              adr = adr.substr(l);
              if (*adr.start() != '.')
                break;

              adr = adr.substr(1);
              l = adr.from_hex(&function);
              if (l == 0)
                break;

              return    segment == segment_nr() && bus_nr() == bus
                     && device_nr() == device && function_nr() == function;
            }

          d_printf(DBG_ERR, "error: PCI/ADR_xxxx:xx:xx.x format error: %.*s\n",
                   tok.len(), tok.start());
          return false;
        }
      else
        return false;
    }

  return true;
}

static const char * const pci_classes[] =
{
  /* 0x00 */ "legacy",
  /* 0x01 */ "mass storage controller",
  /* 0x02 */ "network controller",
  /* 0x03 */ "display controller",
  /* 0x04 */ "multimedia device",
  /* 0x05 */ "memory controller",
  /* 0x06 */ "bridge device",
  /* 0x07 */ "simple communication controller",
  /* 0x08 */ "system peripheral",
  /* 0x09 */ "input device",
  /* 0x0a */ "docking station",
  /* 0x0b */ "processor",
  /* 0x0c */ "serial bus controller",
  /* 0x0d */ "wireless controller",
  /* 0x0e */ "intelligent I/O controller",
  /* 0x0f */ "satellite communication controller",
  /* 0x10 */ "encryption/decryption controller",
  /* 0x11 */ "data acquisition/signal processing controller",
  /* 0x12 */ "processing accelerator",
  /* 0x13 */ "non-essential instrumentation function"
};

static char const * const pci_bridges[] =
{ "Host/PCI Bridge", "ISA Bridge", "EISA Bridge", "Micro Channel Bridge",
  "PCI Bridge", "PCMCIA Bridge", "NuBus Bridge", "CardBus Bridge" };


#if 0
static void
dump_res_rec(Resource_list const *r, int indent)
{
  for (Resource_list::iterator i = r->begin(); i!= r->end(); ++i)
    if (*i)
      {
        i->dump(indent + 2);
        //dump_res_rec(i->child(), indent + 2);
      }
}
#endif

void
Hw::Pci::Dev::dump(int indent) const
{
  char const *classname = "";

  if (cfg.cls_rev >> 24 < sizeof(pci_classes)/sizeof(pci_classes[0]))
    classname = pci_classes[cfg.cls_rev >> 24];

  if ((cfg.cls_rev >> 24) == 0x06)
    {
      unsigned sc = (cfg.cls_rev >> 16) & 0xff;
      if (sc < sizeof(pci_bridges)/sizeof(pci_bridges[0]))
        classname = pci_bridges[sc];
    }

  printf("%*.s%04x:%02x:%02x.%x: %s (0x%06x) [%d%s]\n", indent, " ",
         segment_nr(), (int)bus_nr(), cfg.addr().dev(), cfg.addr().fn(),
         classname, cfg.cls_rev >> 8, cfg.type(),
         cfg.is_multi_function() ? ", multi-func" : "");

  printf("%*.s0x%04x 0x%04x\n", indent + 14, " ", cfg.vendor(), cfg.device());
#ifdef CONFIG_L4IO_PCIID_DB
  char buf[130];
  libpciids_name_device(buf, sizeof(buf), cfg.vendor(), cfg.device());
  printf("%*.s%s\n", indent + 14, " ", buf);
#endif
#if 0
  if (verbose_lvl)
    dump_res_rec(resources(), 0);
#endif
}

Hw::Pci::Dev *
Hw::Pci::find_pci_device(l4_uint16_t seg, l4_uint8_t bus, l4_uint8_t devnr,
                         l4_uint8_t fn)
{
  // start iterating at the root of the device tree to find the device with
  // the Pci::Dev feature that matches the PCI address.
  Hw::Device *root = system_bus();
  Hw::Device *dev = root->children();
  Hw::Device *peek_dev = dev;
  bool parent_move = false;

  d_printf(DBG_DEBUG,
           "Start search for %04x::%02x:%x.%x at root dev: %p (name: %s, hid: "
           "%s), child dev %p\n",
           seg, bus, devnr, fn, root, root->name(), root->hid(), dev);

  while (dev != root)
    {
      d_printf(DBG_DEBUG,
               "> Step: current dev %p (name: %s, hid: %s), parent_move %i\n",
               dev, dev->name(), dev->hid(), parent_move);
      if (parent_move)
        {
          // parent already checked
          peek_dev = dev->next();
          if (!peek_dev)
            {
              dev = dev->parent();
              continue; // skip check and back up
            }
          else
            {
              parent_move = false;
              dev = peek_dev;
            }
        }

      // do check
      Hw::Pci::Dev *pdev = dev->find_feature<Hw::Pci::Dev>();
      if (pdev != nullptr)
        {
          if (pdev->segment_nr() == seg && pdev->bus_nr() == bus
              && pdev->device_nr() == devnr && pdev->function_nr() == fn)
            {
              d_printf(DBG_DEBUG, "\tPCI Dev found for %04x::%02x:%x.%x: %p\n",
                     pdev->segment_nr(), bus, devnr, fn, pdev);
              return pdev;
            }
          else
            d_printf(DBG_DEBUG, "\tPCI dev is: %04x::%02x:%x.%x\n",
                     pdev->segment_nr(), pdev->bus_nr(), pdev->device_nr(),
                     pdev->function_nr());
        }

      peek_dev = dev->children();
      if (!peek_dev)
        // no children
        peek_dev = dev->next();
      if (!peek_dev)
        {
          // no children and no sibling
          peek_dev = dev->parent();
          parent_move = true;
        }
      dev = peek_dev;
    }

  return nullptr;
}
