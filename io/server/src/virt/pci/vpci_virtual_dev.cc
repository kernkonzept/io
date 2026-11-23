/*
 * Copyright (C) 2010-2020, 2025 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include <hw/pci/pci-dev.h>

#include "vpci_virtual_dev.h"
#include "virt/vbus_factory.h"

int
Vi::Pci_virtual_dev::cfg_read(l4_uint32_t reg, l4_uint32_t *v, Cfg_width order)
{
  reg >>= order;
  if ((unsigned)reg >= (_h_len >> order))
    return -L4_ERANGE;

#define RC(x) *v = *((Hw::Pci::Cfg_type<x>::Type const *)_h + reg); break
  *v = 0;
  switch (order)
    {
    case Hw::Pci::Cfg_byte: RC(Hw::Pci::Cfg_byte);
    case Hw::Pci::Cfg_short: RC(Hw::Pci::Cfg_short);
    case Hw::Pci::Cfg_long: RC(Hw::Pci::Cfg_long);
    }

  return 0;
#undef RC
}

int
Vi::Pci_virtual_dev::cfg_write(l4_uint32_t reg, l4_uint32_t v, Cfg_width order)
{
  switch (reg & ~3)
    {
    case 0x4:
      // According to the specification, the status register is read-only and
      // writing `1` to a bit clears it. As the status of a virtual PCI device
      // is never != 0, we just ignore all writes to it.
      if (reg >= 0x6)
        return 0;

      if (reg + (1U << order) > 0x6)
        {
          v &= 0xffff;
          reg = 0x4;
          order = Hw::Pci::Cfg_short;
        }
      break;

    default:
      break;
    }

  reg >>= order;
  if ((unsigned)reg >= (_h_len >> order))
    return -L4_ERANGE;

#define RC(x) *((Hw::Pci::Cfg_type<x>::Type *)_h + reg) = v; break
  switch (order)
    {
    case Hw::Pci::Cfg_byte: RC(Hw::Pci::Cfg_byte);
    case Hw::Pci::Cfg_short: RC(Hw::Pci::Cfg_short);
    case Hw::Pci::Cfg_long: RC(Hw::Pci::Cfg_long);
    }

  return 0;
#undef RC
}

Vi::Pci_dummy::Pci_dummy()
{
  add_feature(std::make_shared<Function>());
}

Vi::Pci_dummy::Function::Function()
{
  memset(_cfg_space, 0, sizeof(_cfg_space));

  _h = &_cfg_space[0];
  _h_len = sizeof(_cfg_space);

  cfg_hdr()->hdr_type = Hw::Pci::Config::HT_normal
                        | Hw::Pci::Config::HT_multi_function;
  cfg_hdr()->vendor_device = 0x02000400;
  cfg_hdr()->status = 0;
  cfg_hdr()->class_rev = 0x36440000;
  cfg_hdr()->cmd = 0x0;
}

namespace {
  static Vi::Dev_factory_t<Vi::Pci_dummy>
    __pci_dummy_factory("PCI_dummy_device");
}
