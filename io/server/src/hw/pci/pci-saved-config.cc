/*
 * Copyright (C) 2010-2020, 2024 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "pci-saved-config.h"

// there is some stray l4_sleep in the code used during config space restore
#include <l4/util/util.h>

void
Hw::Pci::Saved_config::save(Hw::Pci::If *dev)
{
  auto cfg = dev->config();
  for (unsigned i = 0; i < 16; ++i)
    cfg.read(i * 4, &_regs.w[i]);

  for (auto const &c : _caps)
    c->save(cfg);
}

static void
restore_cfg_word(Hw::Pci::Config cfg, l4_uint32_t value, int retry)
{
  l4_uint32_t v;
  cfg.read(0, &v);
  if (v == value)
    return;

  for (;;)
    {
      cfg.write(0, value);
      if (retry-- <= 0)
        return;

      cfg.read(0, &v);
      if (v == value)
        return;

      // MUAHHHH:
      l4_sleep(1);
    }
}

static void
restore_cfg_range(Hw::Pci::Config cfg, l4_uint32_t *saved,
                  unsigned start, unsigned end, unsigned retry = 0)
{
  for (unsigned i = start; i <= end; ++i)
    restore_cfg_word(cfg + (i * 4), saved[i], retry);
}

void
Hw::Pci::Saved_config::restore(Hw::Pci::If *dev)
{
  auto cfg = dev->config();

  if ((read<l4_uint8_t>(Hw::Pci::Config::Header_type)
       & Hw::Pci::Config::HT_mask) == Hw::Pci::Config::HT_normal)
    {
      restore_cfg_range(cfg, _regs.w, 10, 15);
      restore_cfg_range(cfg, _regs.w, 4, 9, 10); //< BARs
      restore_cfg_range(cfg, _regs.w, 0, 3);     //< command and status etc.
    }
  else
    // we do a dumb restore for bridges
    restore_cfg_range(cfg, _regs.w, 0, 15);

  for (auto const &c : _caps)
    c->restore(cfg);
}
