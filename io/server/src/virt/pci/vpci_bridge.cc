/*
 * Copyright (C) 2010-2020 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "debug.h"
#include "vpci_bridge.h"
#include "vpci_virtual_dev.h"

Vi::Pci_bridge::Dev::Dev()
{
  memset(_fns, 0, sizeof(_fns));
}

bool
Vi::Pci_bridge::Dev::empty() const
{
  for (Pci_dev *f : _fns)
    if (f)
      return false;

  return true;
}

int
Vi::Pci_bridge::Dev::add_fn(Vi::Pci_dev *f)
{
  for (unsigned i = 0; i < sizeof(_fns)/sizeof(_fns[0]); ++i)
    {
      if (!_fns[i])
        {
          _fns[i] = f;
          return i;
        }
    }

  return -L4_ENOSPC;
}

bool
Vi::Pci_bridge::Dev::cmp(Vi::Pci_dev const *od) const
{
  for (Pci_dev *f : _fns)
    if (f)
      return f->is_same_device(od);

  return false;
}

void
Vi::Pci_bridge::Dev::sort_fns()
{
  // disabled sorting because the relation of two functions is questionable
#if 0
  unsigned n;
  for (n = 0; n < sizeof(_fns)/sizeof(_fns[0]) && _fns[n]; ++n)
    ;

  if (n < 2)
    return;

  bool exchg = false;

  do
    {
      exchg = false;
      for (unsigned i = 0; i < n - 1; ++i)
        {
          if (_fns[i]->dev()->function_nr() > _fns[i+1]->dev()->function_nr())
            {
              Pci_dev *t = _fns[i];
              _fns[i] = _fns[i+1];
              _fns[i+1] = t;
              exchg = true;
            }
        }
      n -= 1;
    }
  while (exchg && n >= 1);
#endif
}

int
Vi::Pci_bridge::Bus::add_fn(Vi::Pci_dev *pd, unsigned *slot, unsigned *fn)
{
  for (unsigned d = 0; d < Devs && !_devs[d].empty(); ++d)
    if (_devs[d].cmp(pd))
      {
        int added_at = _devs[d].add_fn(pd);
        if (added_at < 0)
          return added_at;

        *slot = d;
        *fn = added_at;
        return 0;
      }

  for (unsigned d = 0; d < Devs; ++d)
    if (_devs[d].empty())
      {
        *slot = d;
        *fn = _devs[d].add_fn(pd); // cannot fail
        return 0;
      }

  return -L4_ENOSPC;
}

int
Vi::Pci_bridge::Bus::add_fn_at(Vi::Pci_dev *pd, unsigned slot, unsigned fn)
{
  if (_devs[slot].fn(fn))
    return -L4_EEXIST;

  _devs[slot].fn(fn, pd);
  return 0;
}

void
Vi::Pci_bridge::Bus::remove_fn_at(unsigned slot, unsigned fn)
{
  _devs[slot].fn(fn, nullptr);
}

int
Vi::Pci_bridge::Bus::highest_empty_slot() const
{
  for (int d = Devs - 1; d >= 0; --d)
    if (_devs[d].empty())
      return d;

  return -L4_ENOSPC;
}

int
Vi::Pci_bridge::add_child(std::unique_ptr<Vi::Device> d)
{
  Vi::Pci_dev *vp = d->find_feature<Vi::Pci_dev>();

  // hm, we do currently not add non PCI devices.
  if (!vp)
    {
      d_printf(DBG_ERR, "warning: device %s is not a PCI device! Ignoring.\n",
               d->name());
      return -L4_EINVAL;
    }

  unsigned dn, fn;
  if (int err = _bus.add_fn(vp, &dn, &fn); err < 0)
    {
      d_printf(DBG_ERR, "error: no free PCI slot for device %s.\n", d->name());
      return err;
    }

  if (int err = Vi::Device::add_child(std::move(d)); err < 0)
    {
      _bus.remove_fn_at(dn, fn);
      return err;
    }

  return 0;
}


int
Vi::Pci_bridge::add_child_fixed(std::unique_ptr<Vi::Device> d, Vi::Pci_dev *vp,
                                unsigned dn, unsigned fn)
{
  if (int err = _bus.add_fn_at(vp, dn, fn); err < 0)
    {
      d_printf(DBG_ERR, "error: PCI slot %02x.%x for device %s is in use.\n",
               dn, fn, d->name());
      return err;
    }

  if (int err = Vi::Device::add_child(std::move(d)); err < 0)
    {
      _bus.remove_fn_at(dn, fn);
      return err;
    }

  return 0;
}


Vi::Pci_bridge *
Vi::Pci_bridge::find_bridge(unsigned bus)
{
  if (0)
    printf("PCI[%p]: look for bridge for bus %x %02x %02x\n",
           this, bus, _subordinate, _secondary);
  if (bus == _secondary)
    return this;

  if (bus < _secondary || bus > _subordinate)
    return 0;

  for (unsigned d = 0; d < Bus::Devs; ++d)
    for (unsigned f = 0; f < Dev::Fns; ++f)
      {
        Vi::Pci_dev *p = _bus.dev(d)->fn(f);
        if (!p)
          break;

        Vi::Pci_bridge *b = p->bridge();
        if (b && (b = b->find_bridge(bus)))
          return b;
      }

  return 0;
}


Vi::Pci_dev *
Vi::Pci_bridge::child_dev(unsigned bus, unsigned char dev, unsigned char fn)
{
  Vi::Pci_bridge *b = find_bridge(bus);
  if (!b)
    return 0;

  if (dev >= Bus::Devs || fn >= Dev::Fns)
    return 0;

  return b->_bus.dev(dev)->fn(fn);
}
