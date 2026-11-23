/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "vpci_pci_bridge.h"
#include "virt/vbus_factory.h"

Vi::Pci_to_pci_bridge::Pci_to_pci_bridge()
{
  add_feature(_function);
}

Vi::Pci_to_pci_bridge::Function::Function(Pci_to_pci_bridge *bridge)
: _bridge(bridge)
{
  memset(_cfg_space, 0, sizeof(_cfg_space));

  _h = &_cfg_space[0];
  _h_len = sizeof(_cfg_space);

  cfg_hdr()->hdr_type = Hw::Pci::Config::HT_pci_bridge;
  cfg_hdr()->vendor_device = 0x02000400;
  cfg_hdr()->status = 0;
  cfg_hdr()->class_rev = 0x06040000;
  cfg_hdr()->cmd = Hw::Pci::Config::CC_decoders;

  cfg_write(Vi::Pci::Config::Primary, 0x00010100, Hw::Pci::Cfg_long);

  Bridge_cfg *bc = bridge_cfg();
  bc->io_base = 0xc0;      bc->io_base_upper = 0;
  bc->io_limit = 0xf0;  bc->io_limit_upper = 0;
  bc->mem_base = 0xa000;
  bc->mem_limit = 0xeff0;
  bc->pref_base = 0xf001; bc->pref_base_upper = 0;
  bc->pref_limit = 0xfff1; bc->pref_limit_upper = 0; //0xffffffff;
}


int
Vi::Pci_to_pci_bridge::Function::cfg_read(l4_uint32_t reg, l4_uint32_t *v,
                                          Cfg_width o)
{
  unsigned mask = ~0U >> (32 - (1U << (o + 3)));
  switch (reg & ~3)
    {
    case 0x18: // bus config stuff
      *v = (_bridge->_bus_config >> ((reg & 3)*8)) & mask;
      return L4_EOK;

    case 0x10: // We have no BARs
    case 0x14:
    case 0x38:
      *v = 0;
      return L4_EOK;

    default:
      break;
    }

  return Vi::Pci_virtual_dev::cfg_read(reg, v, o);
}


int
Vi::Pci_to_pci_bridge::Function::cfg_write(l4_uint32_t reg, l4_uint32_t v,
                                           Cfg_width o)
{
  unsigned mask = (~0U >> (32 - (1U << (o + 3)))) << ((reg & 3) * 8);
  switch (reg & ~3)
    {
    case 0x18:
      _bridge->_bus_config = (_bridge->_bus_config & ~mask)
                             | ((v << ((reg & 3)*8)) & mask);
      return L4_EOK;

    case 0x10: // We have no BARs
    case 0x14:
    case 0x38:
      return L4_EOK;

    default:
      break;
    }
  int r = Vi::Pci_virtual_dev::cfg_write(reg, v, o);

  switch (reg & ~3)
    {
    case 0x1c: // Port I/O base/limit
      *(l4_uint32_t*)(_h + 0x1c) &= 0x0000f000;
      break;
    case 0x20: // MMIO base/limit
      *(l4_uint32_t*)(_h + 0x20) &= 0xfff0fff0;
      break;
    case 0x24: // prefetchable MMIO base/limit
      *(l4_uint32_t*)(_h + 0x24) &= 0xfff0fff0;
      *(l4_uint32_t*)(_h + 0x24) |= 0x00010001;
      break;
    }

  return r;
}


static Vi::Dev_factory_t<Vi::Pci_to_pci_bridge>
  __pci_to_pci_factory("PCI_PCI_bridge");
