/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include <l4/vbus/vdevice-ops.h>

#include "vicu.h"
#include "vbus_factory.h"
#include "server.h"
#include "main.h"
#include "debug.h"
#include "hw/hw_irqs.h"

#include <l4/re/util/cap_alloc>
#include <l4/re/namespace>
#include <l4/re/env>
#include <l4/re/error_helper>
#include <l4/sys/icu>
#include <l4/sys/irq>
#include <l4/sys/debugger.h>

#include <algorithm>
#include <cassert>
#include <map>

Vi::Sw_icu::Sw_icu()
{
  add_feature(std::make_shared<Vicu_feature>(this));
  registry->register_obj(this);
}

Vi::Sw_icu::~Sw_icu()
{
  // Clients may still hold capabilities to the IPC gate when a dynamic vbus is
  // destroyed. Since unregister_obj() neither removes the binding between
  // capability and thread (it can't) nor deletes the capability (it only
  // invokes unmap), the gate would stay bound to the server thread and
  // messages would be dispatched to the destroyed object. Delete the gate
  // instead.
  if (obj_cap().is_valid())
    L4Re::Env::env()->task()->delete_obj(L4::Cap<void>(obj_cap().cap()));

  registry->unregister_obj(this, false);
}

Vi::Sw_icu::Sw_irq_pin *
Vi::Sw_icu::get_msi_pin(unsigned msin)
{
  if (msin >= _num_msis)
    {
      d_printf(DBG_WARN, "use of invalid virtual MSI (number) %u\n", msin);
      return 0;
    }

  std::unique_ptr<Sw_irq_pin> &p = _msis[msin];
  if (!p)
    p = std::make_unique<Sw_irq_pin>(std::make_unique<Msi_irq_pin>(), msin, 0);

  return p.get();
}

int
Vi::Sw_icu::op_msi_info(L4::Icu::Rights, l4_umword_t irqnum, l4_uint64_t source,
                        l4_icu_msi_info_t &info)
{
  d_printf(DBG_ALL, "%s: irqnum=%lx...\n", __func__, irqnum);
  if (!(irqnum & L4::Icu::F_msi))
    return -L4_EINVAL;

  Sw_irq_pin *msi = get_msi_pin(irqnum & ~L4::Icu::F_msi);
  if (!msi)
    return -L4_EINVAL;

  Io_irq_pin::Msi_src *src;

  // interpret source as the device handle and use that to lookup the device
  Vi::Device::Msi_src_info si = source;

  d_printf(DBG_ALL, "%s: irqnum=%lx: source=0x%05x\n",
           __func__, irqnum, (unsigned)source);

  src = get_root()->find_msi_src(si);

  if (!src)
    {
      d_printf(DBG_WARN,
               "warning: MSI source for 0x%llx not found on bus %s\n",
               source, get_root()->name());
      return -L4_ENODEV;
    }

  return msi->msi_info(src, &info);
}

int
Vi::Sw_icu::bind_irq(unsigned irqn, L4::Ipc::Snd_fpage const &irqc)
{
  if (!irqc.cap_received())
    return -L4_EINVAL;

  d_printf(DBG_ALL, "%s[%p]: bind_irq(%u, ...)\n", name(), this, irqn);

  Sw_irq_pin *irq;
  if (irqn & L4::Icu::F_msi)
    {
      irq = get_msi_pin(irqn & ~L4::Icu::F_msi);
      if (!irq)
        return -L4_ENOENT;
    }
  else
    {
      Irq_set::iterator i = _irqs.find(irqn);
      if (i == _irqs.end())
        return -L4_ENOENT;
      irq = i->second.get();
    }

  int err = irq->bind(server_iface()->get_rcv_cap(0));
  if (err < 0)
    d_printf(DBG_ERR, "ERROR: binding irq %u, result is %d (%s)\n", irqn, err, l4sys_errtostr(err));

  return err;
}

int
Vi::Sw_icu::unbind_irq(unsigned irqn, L4::Ipc::Snd_fpage const &/*irqc*/)
{
  d_printf(DBG_ALL, "%s[%p]: unbind_irq(%u, ...)\n", name(), this, irqn);

  Irq_set::iterator i;
  if (irqn & L4::Icu::F_msi)
    {
      i = _msis.find(irqn & ~L4::Icu::F_msi);
      if (i == _msis.end())
        return -L4_ENOENT;
    }
  else
    {
      i = _irqs.find(irqn);
      if (i == _irqs.end())
        return -L4_ENOENT;
    }
  // could check the validity of the cap too, however we just don't care
  return i->second->unbind();
}

void
Vi::Sw_icu::unbind_all()
{
  for (auto const &i : _irqs)
    if (i.second->bound())
      i.second->unbind();

  for (auto const &i : _msis)
    if (i.second->bound())
      i.second->unbind();
}

int
Vi::Sw_icu::set_mode(unsigned irqn, l4_umword_t mode)
{
  if (irqn & L4::Icu::F_msi)
    {
      d_printf(DBG_WARN, "Setting mode for MSI is useless, ignoring\n");
      return 0;
    }

  Irq_set::iterator i = _irqs.find(irqn);
  if (i == _irqs.end())
    return -L4_ENOENT;

  return i->second->set_mode(mode);
}

int
Vi::Sw_icu::unmask_irq(unsigned irqn)
{
  Irq_set *interrupts;

  if (irqn & L4::Icu::F_msi)
    {
      interrupts = &_msis;
      irqn &= ~L4::Icu::F_msi;
    }
  else
    interrupts = &_irqs;

  Irq_set::iterator i = interrupts->find(irqn);

  if (i == interrupts->end())
    return -L4_ENOENT;

  if (!i->second->unmask_via_icu())
    return -L4_EINVAL;

  return i->second->unmask();
}


bool
Vi::Sw_icu::irqs_allocated(Resource const *r)
{
  for (unsigned n = r->start(); n <= r->end(); ++n)
    {
      if (_irqs.find(n) == _irqs.end())
	return false;
    }

  return true;
}

bool
Vi::Sw_icu::add_irqs(Resource const *r)
{
  for (unsigned n = r->start(); n <= r->end(); ++n)
    {
      if (_irqs.find(n) != _irqs.end())
	continue;

      Io_irq_pin *ri = Hw::Irqs::real_irq(n);
      if (!ri)
        {
          d_printf(DBG_ERR, "ERROR: No IRQ%d available.\n", n);
          continue;
        }
      _irqs.emplace(n, std::make_unique<Sw_irq_pin>(ri, n, r->flags()));
    }
  return true;
}

/**
 * Allocate a virtual IRQ number for an interrupt without a fixed number.
 *
 * Fixed IRQs are added with the number of the system ICU, see add_irqs().
 * Allocated numbers start behind the IRQs of the system ICU. Thus they cannot
 * collide with a fixed IRQ that is added later, e.g. by a device that is added
 * to the vbus at runtime.
 */
int
Vi::Sw_icu::alloc_irq(unsigned flags, Io_irq_pin *be)
{
  unsigned i = std::max(1U, system_icu()->info.nr_irqs);
  for (auto it = _irqs.lower_bound(i); it != _irqs.end() && it->first == i;
       ++it)
    ++i;

  if (i >= L4::Icu::F_msi)
    return -L4_ENOSPC;

  _irqs.emplace(i, std::make_unique<Sw_irq_pin>(be, i, flags));
  return i;
}

int
Vi::Sw_icu::Vicu_feature::dispatch(l4_umword_t, l4_uint32_t func,
                                   L4::Ipc::Iostream &ios)
{
  if (func != L4vbus_vicu_get_cap)
    return -L4_ENOSYS;

  ios << _icu->obj_cap();
  return L4_EOK;
}

//static VBus_factory<Sw_icu> __vicu_factory("Vicu");

int
Vi::Sw_icu::Sw_irq_pin::trigger() const
{
  return l4_error(_irq->trigger());
}


unsigned
Vi::Sw_icu::Sw_irq_pin::l4_type() const
{
  return (type() & S_irq_type_mask) / Resource::Irq_type_base;
}

int
Vi::Sw_icu::Sw_irq_pin::set_mode(l4_umword_t mode)
{
  return _master->set_mode(mode & L4_IRQ_F_MASK);
}

bool
Vi::Sw_icu::Sw_irq_pin::bound()
{
  if (!_irq)
    return false;

  // recheck if the bound IRQ object is gone
  if (l4_error(_irq.validate()) == 1)
    return true;

  // could not validate the IRQ capability, assume the IRQ is deleted
  _unbind(true);
  return false;
}

int
Vi::Sw_icu::Sw_irq_pin::_direct_bind(Triggerable const &irq)
{
  // the first irq shall be attached to a hw irq
  d_printf(DBG_DEBUG2, "IRQ %d -> client\nIRQ mode = %x -> %x\n",
           irqn(), type(), l4_type());
  int err = _master->bind(irq, l4_type());
  if (err < 0)
    return err;

  _irq = irq;
  _master->inc_sw_irqs();
  if (err == 1)
    _state |= S_unmask_via_icu;

  d_printf(DBG_DEBUG2, "  bound irq %u -> err=%d\n", irqn(), err);
  return err;
}

int
Vi::Sw_icu::Sw_irq_pin::bind(L4::Cap<void> rc)
{
  if (bound())
    return -L4_EPERM;

  auto irq = L4Re::chkcap(L4Re::Util::make_shared_cap<L4::Triggerable>(),
                          "allocating IRQ capability");

  irq.get().move(L4::cap_cast<L4::Triggerable>(rc));

  if (_master->sw_irqs() == 0)
    return _direct_bind(irq);
  else if (!_master->shared())
    return -L4_EBUSY;
  else
    {
      d_printf(DBG_ERR, "IRQ %d: chaining not supported\n", irqn());
      return -L4_EBUSY;
    }
}

int
Vi::Sw_icu::Sw_irq_pin::_unbind(bool deleted)
{
  int err = 0;
  _master->dec_sw_irqs();
  if (_master->sw_irqs() == 0)
    _master->unbind(deleted);

  _irq.reset();
  _state &= S_irq_type_mask;
  return err;
}

int
Vi::Sw_icu::Sw_irq_pin::unbind()
{
  if (!_master)
    return -L4_EINVAL;

  if (!_master->sw_irqs())
    return -L4_EINVAL;

  if (bound())
    return _unbind(false);

  return 0;
}
