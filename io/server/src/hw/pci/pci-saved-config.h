/*
 * Copyright (C) 2010-2020, 2024 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include "pci-cfg.h"
#include "pci-if.h"

#include <forward_list>
#include <memory>

namespace Hw { namespace Pci {

class Saved_cap
{
public:
  explicit Saved_cap(unsigned reg) : _reg(reg) {}
  virtual ~Saved_cap() = 0;
  void save(Config cfg) { _save(cfg + _reg); }
  void restore(Config cfg) { _restore(cfg + _reg); }

  unsigned cap_offset() const { return _reg; }

private:
  unsigned _reg;

  virtual void _save(Config cfg) = 0;
  virtual void _restore(Config cfg) = 0;
};

class Saved_config
{
public:
  template<typename T>
  T read(unsigned reg)
  {
    switch (cfg_width<T>::width)
      {
      case Cfg_byte:  return _regs.b[reg];
      case Cfg_short: return _regs.h[reg >> 1];
      case Cfg_long:  return _regs.w[reg >> 2];
      }
  }

  void save(If *dev);
  void restore(If *dev);

  /// The saved capability of type `T`, nullptr if there is none.
  template<typename T>
  T *find_cap() const
  {
    for (auto const &c : _caps)
      if (auto *t = dynamic_cast<T *>(c.get()))
        return t;

    return nullptr;
  }

  void add_cap(std::unique_ptr<Saved_cap> cap)
  { _caps.push_front(std::move(cap)); }

private:
  typedef std::forward_list<std::unique_ptr<Saved_cap>> Cap_list;
  union
  {
    l4_uint32_t w[16];
    l4_uint16_t h[16*2];
    l4_uint8_t  b[16*4];
  } _regs;

  Cap_list _caps;
};

inline Saved_cap::~Saved_cap() = default;

} }
