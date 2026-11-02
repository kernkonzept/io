/*
 * Copyright (C) 2025-2026 Kernkonzept GmbH.
 * Author(s): Jean Wolter <jean.wolter@kernkonzept.com>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include <l4/re/util/meta>
#include <l4/re/util/object_registry>
#include <l4/re/util/br_manager>
#include <l4/re/util/cap_alloc>

#include <l4/sys/factory>
#include <l4/sys/task>
#include <l4/sys/debugger.h>

#include <l4/sys/cxx/ipc_epiface>
#include <l4/sys/cxx/ipc_varg>
#include <l4/cxx/string>

#include <l4/re/env>
#include <l4/re/util/debug>
#include <l4/re/error_helper>

#include <charconv>
#include <climits>
#include <string>

#include "main.h"
#include "vbus_factory.h"
#include "vbus_factory_srv.h"

namespace {

/// Get the value of a factory argument that must be a string.
bool
string_arg(L4::Ipc::Varg const &arg, cxx::String *str)
{
  if (!arg.is_of<char const *>() || arg.length() < 1)
    return false;

  // The length includes the terminating zero.
  *str = cxx::String(arg.value<char const *>(), arg.length() - 1);
  return true;
}

/// Get the value of a factory argument that must be a non-negative integer.
bool
unsigned_arg(L4::Ipc::Varg const &arg, unsigned *v)
{
  l4_umword_t val;
  if (arg.is_of<l4_umword_t>())
    val = arg.value<l4_umword_t>();
  else if (arg.is_of<l4_mword_t>() && arg.value<l4_mword_t>() >= 0)
    val = arg.value<l4_mword_t>();
  else
    return false;

  if (val > UINT_MAX)
    return false;

  *v = val;
  return true;
}

/// Parse a decimal number that spans the whole string.
bool
parse_unsigned(cxx::String const &str, unsigned *v)
{
  auto [end, err] = std::from_chars(str.start(), str.end(), *v);
  return err == std::errc() && end == str.end();
}

/**
 * Register a new object at the server and hand out a capability to it.
 *
 * The capability of io to the object does not count as reference. So io gets
 * notified by the deletion IRQ when the last capability of the clients is
 * gone.
 */
long
register_object(L4::Epiface *obj, L4::Ipc::Cap<void> &res)
{
  if (!registry->register_obj(obj))
    return -L4_ENOMEM;

  auto cap = L4::cap_cast<L4::Kobject>(obj->obj_cap());
  cap->dec_refcnt(1);
  res = L4::Ipc::make_cap(cap, L4_CAP_FPAGE_RWSD);
  return L4_EOK;
}

/// Is the last capability of the clients to `obj` gone?
bool
is_orphaned(L4::Epiface const *obj)
{
  return !obj->obj_cap().validate().label();
}

}

Vbus_factory::Vbus_factory(Inhibitor_mux *mux, unsigned depth,
                           std::shared_ptr<Quota> obj_quota,
                           std::shared_ptr<Quota> msis_quota, Lease lease)
: _mux(mux), _msis_quota(std::move(msis_quota)),
  _obj_quota(std::move(obj_quota)), _lease(std::move(lease)), _depth(depth)
{}

Vbus_factory::~Vbus_factory()
{
  // Clients may still hold capabilities to the IPC gate. Delete it so that
  // no message is dispatched to the destroyed object.
  if (obj_cap().is_valid())
    L4Re::Env::env()->task()->delete_obj(L4::Cap<void>(obj_cap().cap()));
  registry->unregister_obj(this, false);
}

long
Vbus_factory::op_create(L4::Factory::Rights, L4::Ipc::Cap<void> &res,
                        l4_umword_t type, L4::Ipc::Varg_list_ref va)
{
  if (type == static_cast<l4_umword_t>(L4vbus::Vbus::Protocol))
    return create_vbus(res, va);

  if (type == static_cast<l4_umword_t>(L4::Factory::Protocol))
    return create_factory(res, va);

  return -L4_EINVAL;
}

long
Vbus_factory::create_vbus(L4::Ipc::Cap<void> &res, L4::Ipc::Varg_list_ref va)
{
  cxx::String arg;
  if (!string_arg(va.pop_front(), &arg))
    return -L4_EINVAL;

  if (char const *name = arg.starts_with("vbus="))
    return claim_static_vbus(arg.substr(name), res);

  if (arg != "new")
    return -L4_EINVAL;

  // The arguments reside in the UTCB. Copy them because creating the vbus
  // involves IPC, which overwrites the UTCB.
  unsigned num_msis = 0;
  char name[L4VBUS_DEV_NAME_LEN] = "dynamic";
  for (L4::Ipc::Varg opt = va.pop_front(); !opt.is_nil(); opt = va.pop_front())
    {
      if (!string_arg(opt, &arg))
        return -L4_EINVAL;

      if (char const *v = arg.starts_with("num_msis="))
        {
          if (!parse_unsigned(arg.substr(v), &num_msis))
            return -L4_EINVAL;
        }
      else if (char const *v = arg.starts_with("name=");
               v && (arg.end() - v) < L4VBUS_DEV_NAME_LEN)
        {
          memcpy(name, v, arg.end() - v);
          name[arg.end() - v] = '\0';
        }
      else
        return -L4_EINVAL;
    }

  Lease vbus_obj = _obj_quota->take(1);
  Lease vbus_msis = _msis_quota->take(num_msis);
  if (!vbus_obj || !vbus_msis)
    return -L4_ENOMEM;

  // Devices on the vbus draw from the object quota of the factory.
  auto vbus = std::make_unique<Vi::System_bus>(_mux, _obj_quota,
                                               std::move(vbus_obj),
                                               std::move(vbus_msis));
  vbus->name(name);
  vbus->set_num_msis(num_msis);

  if (long err = register_object(vbus.get(), res); err < 0)
    return err;

  d_printf(DBG_INFO, "Created dynamic Vbus endpoint 0x%lx for '%s'\n",
           vbus->obj_cap().cap() >> L4_CAP_SHIFT, vbus->name());

  _vbusses.push_back(std::move(vbus));

  return L4_EOK;
}

long
Vbus_factory::create_factory(L4::Ipc::Cap<void> &res,
                             L4::Ipc::Varg_list_ref va)
{
  // Factory nesting depth is limited to prevent stack overflows in io.
  if (_depth >= Max_factory_depth)
    return -L4_EPERM;

  unsigned max_objects;
  unsigned max_msis;
  if (!unsigned_arg(va.pop_front(), &max_objects)
      || !unsigned_arg(va.pop_front(), &max_msis)
      || !va.pop_front().is_nil())
    return -L4_EINVAL;

  // The child factory takes one object for itself in addition to the
  // objects it may create.
  Lease lease = _obj_quota->take(1);
  if (!lease)
    return -L4_ENOMEM;

  auto obj_quota = Quota::create(*_obj_quota, max_objects);
  auto msis_quota = Quota::create(*_msis_quota, max_msis);
  if (!obj_quota || !msis_quota)
    return -L4_ENOMEM;

  auto factory = std::make_unique<Vbus_factory>(_mux, _depth + 1,
                                                std::move(obj_quota),
                                                std::move(msis_quota),
                                                std::move(lease));
  if (long err = register_object(factory.get(), res); err < 0)
    return err;

  _factories.push_back(std::move(factory));

  return L4_EOK;
}

/**
 * Destroy all objects whose last capability is gone.
 *
 * Destroying a child factory destroys all objects that it created. The quota
 * of destroyed objects goes back to the factory.
 */
void
Vbus_factory::destroy_orphans()
{
  for (auto it = _factories.begin(); it != _factories.end();)
    {
      Vbus_factory *f = it->get();
      if (is_orphaned(f))
        {
          d_printf(DBG_INFO, "Client of Vbus factory %p has gone.\n", f);
          it = _factories.erase(it);
        }
      else
        {
          f->destroy_orphans();
          ++it;
        }
    }

  for (auto it = _vbusses.begin(); it != _vbusses.end();)
    {
      Vi::System_bus *vbus = it->get();
      if (is_orphaned(vbus))
        {
          d_printf(DBG_INFO, "Client on dynamic vbus %p %s has gone.\n",
                   vbus, vbus->name());
          it = _vbusses.erase(it);
        }
      else
        ++it;
    }
}

IO_factory::IO_factory(Inhibitor_mux *mux)
: Vbus_factory(mux, 0, Quota::create(UINT_MAX),
               Quota::create(system_icu()->info.nr_msis)),
  _del_cap_irq{this}
{
  char const *svr = "svr";
  L4::Cap<L4::Rcv_endpoint> cap =
    L4Re::Env::env()->get_cap<L4::Rcv_endpoint>(svr);

  if (!cap)
    {
      d_printf(DBG_ERR,
               "Missing server endpoint %s, dynamic factory interface not available\n",
               svr);
      return;
    }

  if (!registry->register_obj(this, cap))
    {
      d_printf(DBG_ERR, "Could not register factory interface on '%s': %s,"
               "dynamic factory interface not available\n",
               svr, l4sys_errtostr(cap.cap()));
      return;
    }

  l4_debugger_set_object_name(cap.cap(), "IO_Factory");

  _active = true;
  auto c = L4Re::chkcap(registry->register_irq_obj(&_del_cap_irq),
                        "Failed to acquire deletion IRQ object for dynamic client management.");
  L4Re::chksys(L4Re::Env::env()->main_thread()->register_del_irq(c),
               "Failed to register deletion IRQ with kernel for dynamic client management.");
}

void IO_factory::handle_irq()
{
  // Check for orphaned Vbus endpoints
  for (auto *vbus : _busses)
    {
      if (vbus->obj_cap() && !vbus->obj_cap().validate().label())
        {
          auto c = vbus->obj_cap();
          // reset dma domains and IRQs here, for the next client
          vbus->reset_dma_domains();
          vbus->unbind_irqs();
          d_printf(DBG_INFO,
                   "Client on vbus %p %s has gone. Releasing cap %lx\n",
                   vbus, vbus->name(), c.cap());
          registry->unregister_obj(vbus);
        }
    }

  destroy_orphans();
}

Vi::System_bus *IO_factory::lookup_vbus(cxx::String const &opt)
{
  for (auto *vbus : _busses)
    if (cxx::String(vbus->name()) == opt)
      return vbus;

  return nullptr;
}

void IO_factory::add_vbus(Vi::System_bus *vbus)
{
  l4_int64_t num_msis = vbus->num_msis();
  if (num_msis < 0 || num_msis > _msis_quota->left())
    {
      d_printf(DBG_ERR, "error: vbus '%s' exceeds the number of MSIs: "
                        "%lld requested, %u available.\n",
               vbus->name(), num_msis, _msis_quota->left());
      num_msis = _msis_quota->left();
    }

  _msis_quota->reserve_permanently(num_msis);
  _busses.push_back(vbus);
}

long IO_factory::claim_static_vbus(cxx::String const &name,
                                   L4::Ipc::Cap<void> &res)
{
  auto *vbus = lookup_vbus(name);
  if (!vbus)
    return -L4_ENODEV;

  if (vbus->obj_cap())
    return -L4_EEXIST;

  // register Vbus endpoint
  L4Re::chkcap(registry->register_obj(vbus), "Register vbus endpoint");

  // decrement ref counter to get a notification when the last
  // external reference vanishes
  vbus->obj_cap()->dec_refcnt(1);

  d_printf(DBG_INFO, "Created Vbus endpoint 0x%lx for '%s'\n",
           vbus->obj_cap().cap() >> L4_CAP_SHIFT, vbus->name());

  res = vbus->obj_cap();
  return L4_EOK;
}
