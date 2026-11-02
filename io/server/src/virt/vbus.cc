/*
 * (c) 2010 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *          Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include <l4/bid_config.h>
#include <l4/re/env>
#include <l4/re/namespace>

#include <l4/re/error_helper>

#include <l4/vbus/vbus_types.h>
#include <l4/vbus/vdevice-ops.h>
#include <l4/vbus/vbus_pm-ops.h>

#include <cstdio>

#include "debug.h"
#include "hw/hw_msi.h"
#include "vbus.h"
#include "vmsi.h"
#include "vicu.h"
#include "server.h"
#include "res.h"
#include "cfg.h"
#include "vbus_factory.h"

Vi::System_bus::Root_resource_factory::Factory_list
  Vi::System_bus::Root_resource_factory::_factories(true);

namespace {

class Root_irq_rs : public Vi::System_bus::Root_bus_rs
{
private:
  Vi::Sw_icu *_icu;

  /// Create the virtual ICU as child device of the bus.
  void create_icu()
  {
    auto icu = std::make_unique<Vi::Sw_icu>();
    _icu = icu.get();
    _bus->add_child(std::move(icu));
  }

public:
  Root_irq_rs(Vi::System_bus *bus)
    : Root_bus_rs(bus)
  {
    create_icu();
    _bus->sw_icu(_icu);
    _icu->name("L4ICU");
  }

  char const *res_type_name() const override
  { return "Root IRQ"; }

  bool request(Resource *parent, Device *,
               std::shared_ptr<Resource> const &child, Device *) override
  {
    if (0)
      {
        printf("VBUS: IRQ resource request: ");
        child->dump();
      }

    if (!parent)
      return false;

    if (!_icu)
      {
        create_icu();
        _bus->sw_icu(_icu);
      }

    d_printf(DBG_DEBUG2, "Add IRQ resources to vbus: ");
    if (dlevel(DBG_DEBUG2))
      child->dump();

    _icu->add_irqs(child.get());
    return add_resource_to_bus(child);
  };

  bool alloc(Resource *parent, Device *,
             std::shared_ptr<Resource> const &child, Device *, bool) override
  {
    d_printf(DBG_DEBUG2, "Allocate virtual IRQ resource ...\n");
    if (dlevel(DBG_DEBUG2))
      child->dump();

    auto msi = std::dynamic_pointer_cast<Vi::Msi_resource>(child);
    if (!msi || !parent)
      return false;

    d_printf(DBG_DEBUG2, "  Allocate Virtual MSI...\n");

    if (!_icu)
      create_icu();

    int nr = _icu->alloc_irq(msi->flags(), msi->hw_msi());
    if (nr < 0)
      {
        d_printf(DBG_ERR, "ERROR: cannot allocate MSI resource\n");
        return false;
      }

    msi->start_end(nr, nr);
    msi->del_flags(Resource::F_disabled);

    if (dlevel(DBG_DEBUG2))
      {
        msi->dump(4);
        msi->hw_msi()->dump(4);
      }

    return add_resource_to_bus(msi);
  }

  void assign(Resource *, std::shared_ptr<Resource> const &) override
  {
    d_printf(DBG_ERR, "internal error: cannot assign to root Root_irq_rs\n");
  }

  bool adjust_children(Resource *) override
  {
    d_printf(DBG_ERR, "internal error: cannot adjust root Root_irq_rs\n");
    return false;
  }
};

class Root_x_rs : public Vi::System_bus::Root_bus_rs
{
public:
  Root_x_rs(Vi::System_bus *bus) : Root_bus_rs(bus)
  {}

  char const *res_type_name() const override
  { return "Root X"; }

  bool request(Resource *parent, Device *,
               std::shared_ptr<Resource> const &child, Device *) override
  {
    if (0)
      {
        printf("VBUS: X resource request: ");
        child->dump();
      }

    if (!parent)
      return false;


    return add_resource_to_bus(child);
  }

  bool alloc(Resource *, Device *, std::shared_ptr<Resource> const &, Device *,
             bool) override
  { return false; }

  void assign(Resource *, std::shared_ptr<Resource> const &) override
  {
    d_printf(DBG_ERR, "internal error: cannot assign to root Root_x_rs\n");
  }

  bool adjust_children(Resource *) override
  {
    d_printf(DBG_ERR, "internal error: cannot adjust root Root_x_rs\n");
    return false;
  }
};

class Root_dma_domain_rs : public Vi::System_bus::Root_bus_rs
{
public:
  Root_dma_domain_rs(Vi::System_bus *bus) : Root_bus_rs(bus)
  {}

  char const *res_type_name() const override
  { return "Root DMA domain"; }

  bool request(Resource *, Device *, std::shared_ptr<Resource> const &child,
               Device *) override
  { return add_resource_to_bus(child); }

  bool alloc(Resource *, Device *, std::shared_ptr<Resource> const &, Device *,
             bool) override
  { return false; }

  void assign(Resource *, std::shared_ptr<Resource> const &) override
  {
    d_printf(DBG_ERR, "internal error: cannot assign to root Root_dma_domain_rs\n");
  }

  bool adjust_children(Resource *) override
  {
    d_printf(DBG_ERR, "internal error: cannot adjust root Root_dma_domain_rs\n");
    return false;
  }
};
}



Vi::System_bus::System_bus(Inhibitor_mux *mux)
: Vi::System_bus(mux, nullptr, Lease{}, Lease{})
{}

Vi::System_bus::System_bus(Inhibitor_mux *mux,
                           std::shared_ptr<Quota> dev_quota,
                           Lease self, Lease msis)
: Inhibitor_provider(mux), _dev_quota(std::move(dev_quota)),
  _self(std::move(self)), _msis(std::move(msis)), _sw_icu(0)
{
  _handle = 0; // the vBUS root device always has handle 0
  _devices_by_id.push_back(this);
  register_property("num_msis", &_num_msis);
  add_feature(std::make_shared<Vbus_feature>(this));
  add_resource(std::make_shared<Root_resource>(
    Resource::Irq_res, std::make_shared<Root_irq_rs>(this)));
  auto x = std::make_shared<Root_x_rs>(this);
  add_resource(std::make_shared<Root_resource>(Resource::Mmio_res
                                               | Resource::Mem_type_rw, x));
  add_resource(std::make_shared<Root_resource>(Resource::Mmio_res
                                               | Resource::Mem_type_rw
                                               | Resource::F_prefetchable, x));
  add_resource(std::make_shared<Root_resource>(Resource::Io_res, x));
  add_resource(std::make_shared<Root_resource>(Resource::Clock_res, x));
  add_resource(std::make_shared<Root_resource>(
    Resource::Dma_domain_res,
    std::make_shared<Root_dma_domain_rs>(this)));

  for (auto const *i: Root_resource_factory::_factories)
    add_resource(i->create(this));
}

Vi::System_bus::~System_bus() noexcept
{
  // Destroy the devices of the bus first, while the bus is still intact.
  destroy_children();

  // Clients may still hold capabilities to the IPC gate. Delete it so that
  // no message is dispatched to the destroyed object.
  if (obj_cap().is_valid())
    L4Re::Env::env()->task()->delete_obj(L4::Cap<void>(obj_cap().cap()));
  registry->unregister_obj(this, false);
  revoke_mappings();
  reset_dma_domains();
}

/**
 * Add the region described by `r` to the resource set `rs`.
 *
 * Overlapping regions are merged. This is only possible if they are of the
 * same kind and if the new region either is fully included in an existing
 * region or fully includes all overlapping regions.
 */
bool
Vi::System_bus::add_resource_to_set(Resource_set *rs,
                                    std::shared_ptr<Resource> const &r)
{
  auto lower = rs->lower_bound(r);
  auto upper = rs->upper_bound(r);

  // no overlapping resource
  if (lower == upper)
    {
      rs->insert(r);
      return true;
    }

  // Helper to avoid clang warning that typeid(*r) has side effects.
  auto is_typeof_r = [rp = r.get()](Resource const *other) -> bool
    { return typeid(*rp) == typeid(*other); };

  // at least one overlapping resource entry found
  Resource const *l = lower->get();
  if (!is_typeof_r(l))
    {
      if (dlevel(DBG_ERR))
        {
          printf("error: overlapping incompatible resources for vbus\n");
          printf("       new:   "); r->dump(); puts(" conflicts with");
          printf("       found: "); l->dump(); puts("");
        }
      return false;
    }

  if (l->contains(*r))
    // already fully included
    return true;

  for (auto it = lower; it != upper; ++it)
    {
      Resource const *i = it->get();
      bool same_type = is_typeof_r(i);
      if (!same_type || !r->contains(*i))
        {
          if (dlevel(DBG_ERR))
            {
              printf("error: %s resources for vbus\n",
                     same_type ? "oddly overlapping" : "overlapping incompatible");
              printf("       new:   "); r->dump(); puts(" conflicts with");
              printf("       found: "); i->dump(); puts("");
            }
          return false;
        }
    }

  // r is a superset of [lower, upper); replace existing elements with r
  rs->erase(lower, upper);
  rs->insert(r);
  return true;
}

/**
 * Add the region described by `r` to the VBUS resources.
 *
 * Adds the resource to the resources available through this V-BUS.
 * This also supports overlapping resources by merging them together.
 */
bool
Vi::System_bus::add_resource_to_bus(std::shared_ptr<Resource> const &r)
{
  return add_resource_to_set(&_resources, r);
}

bool
Vi::System_bus::resource_allocated(Resource const *r) const
{
  if (r->disabled())
    return false;

  auto i = _resources.find(r);
  if (i == _resources.end())
    return false;

  return (*i)->contains(*r);
}

int
Vi::System_bus::pm_suspend()
{
  inhibitor_release(L4VBUS_INHIBITOR_SUSPEND);

  return 0;
}

int
Vi::System_bus::pm_resume()
{
  inhibitor_acquire(L4VBUS_INHIBITOR_SUSPEND, "vbus active");

  return 0;
}

void
Vi::System_bus::dump_resources() const
{
  for (auto i = _resources.begin();
       i != _resources.end(); ++i)
    (*i)->dump();
}

int
Vi::System_bus::request_resource(L4::Ipc::Iostream &ios)
{
  l4vbus_resource_t res;
  if (!ios.get(res))
    return -L4_EMSGTOOSHORT;

  Resource ires(res.type, res.start, res.end);
  if (!ires.valid())
    return -L4_EINVAL;

  if (dlevel(DBG_DEBUG2))
    {
      printf("request resource: ");
      ires.dump();
      puts("");
    }

  auto i = _resources.find(&ires);

  if (0)
    dump_resources();

  if (i == _resources.end() || !(*i)->contains(ires))
    return -L4_ENOENT;

  if (0)
    if (dlevel(DBG_DEBUG))
      {
        printf("  found resource: ");
        (*i)->dump();
        puts("");
      }

  if (res.type == L4VBUS_RESOURCE_PORT)
    {
      l4_uint64_t sz = res.end + 1 - res.start;

      int szl2 = 0;
      while ((1UL << szl2) < sz)
        ++szl2;

      if ((1UL << szl2) > sz)
        --szl2;

      ios << L4::Ipc::Snd_fpage::io(res.start, szl2, L4_FPAGE_RWX);
      return L4_EOK;
    }


  return -L4_ENOENT;
}

int
Vi::System_bus::assign_dma_domain(L4::Ipc::Iostream &ios)
{
  L4Re::Util::Unique_cap<L4Re::Dma_space> dma_space;

  l4_msgtag_t tag = ios.tag();
  if (tag.words() > L4::Ipc::Msg::Mr_words - L4::Ipc::Msg::Item_words)
    return -L4_EMSGTOOLONG;

  unsigned id, flags;
  ios >> id >> flags;

  bool is_bind = flags & L4VBUS_DMAD_BIND;

  // For bind, a valid Dma_space capability is required! For unbind, we
  // silently ignore it.
  if (tag.items())
    {
      L4::Ipc::Snd_fpage spc;
      int r = L4::Ipc::Msg::msg_get(
          reinterpret_cast<char *>(&l4_utcb_mr_u(ios.utcb())->mr[tag.words()]),
          0, L4::Ipc::Msg::Item_bytes, spc);

      if (r < 0)
        return r;

      if (!spc.cap_received())
        return -L4_EINVAL;

      dma_space = L4Re::Util::Unique_cap<L4Re::Dma_space>(
        server_iface()->rcv_cap<L4Re::Dma_space>(0));
      if (int err = server_iface()->realloc_rcv_cap(0); err < 0)
        return err;
    }
  else if (is_bind)
    return -L4_EINVAL;

  Dma_domain_if *d = 0;
  if (id == ~0U)
    {
      d = &_dma_domains;
      if (_dma_domains.domains().empty())
        {
          d_printf(DBG_WARN, "vbus %s does not support a global DMA domain\n",
                   name());
          return -L4_ENOENT;
        }
    }
  else
    {
      Resource ires(Resource::Dma_domain_res, id, id);
      auto i = _resources.find(&ires);
      if (i == _resources.end() || !(*i)->contains(ires))
        return -L4_ENOENT;

      d = dynamic_cast<Dma_domain_if *>(i->get());
      if (!d)
        {
          d_printf(DBG_ERR, "%s:%d: error: internal IO error,"
                            " DMA resource not of a Dma_domain\n",
                   __FILE__, __LINE__);
          return -L4_EINVAL;
        }
    }

  return is_bind ? d->set_dma_space(std::move(dma_space), this)
                 : d->clear_dma_space(this);
}

/**
 * Revoke the MMIO and I/O port mappings that clients obtained through this
 * vbus.
 *
 * The MMIO mappings of io are shared by all virtual buses. So the mappings of
 * the same region obtained through other virtual buses are revoked as well.
 * Their clients just fault them in again. This is not possible for I/O ports,
 * though. Thus, only a single vbus client shall use the I/O ports of a device.
 */
void
Vi::System_bus::revoke_mappings() const
{
  for (auto const &r : _resources)
    r->revoke_resource();
}

void
Vi::System_bus::reset_dma_domains()
{
  _dma_domains.clear_dma_space(this);
}

Vi::System_bus::Dma_domains::Domains
Vi::System_bus::Dma_domains::domains() const
{
  Domains doms;
  Resource pivot(Resource::Dma_domain_res, 0, 0);
  for (auto i = _bus->_resources.lower_bound(&pivot);
       i != _bus->_resources.end()
       && (*i)->type() == Resource::Dma_domain_res;
       ++i)
    if (auto *d = dynamic_cast<Dma_domain *>(i->get()))
      doms.push_back(d);

  return doms;
}

void
Vi::System_bus::unbind_irqs()
{
  if (_sw_icu)
    _sw_icu->unbind_all();
}

int
Vi::System_bus::op_map(L4Re::Dataspace::Rights,
                       L4Re::Dataspace::Offset offset,
                       L4Re::Dataspace::Map_addr spot,
                       L4Re::Dataspace::Flags flags,
                       L4::Ipc::Snd_fpage &fp)
{

  Resource pivot(L4VBUS_RESOURCE_MEM, offset, offset);
  auto r = _resources.find(&pivot);

  if (r == _resources.end())
    {
      if (dlevel(DBG_INFO))
        {
          printf("request: no MMIO resource at %llx\n", offset);
          printf("Available resources:\n");
          dump_resources();
        }
      return -L4_ERANGE;
    }

  offset = l4_trunc_page(offset);

  l4_addr_t st = l4_trunc_page((*r)->start());
  l4_addr_t adr = (*r)->map_iomem();

  if (!adr)
    return -L4_ENOMEM;

  adr = l4_trunc_page(adr);

  l4_addr_t addr = offset - st + adr;
  unsigned char order
    = l4_fpage_max_order(L4_PAGESHIFT,
        addr, addr, addr + (*r)->size(), spot);

  L4::Ipc::Snd_fpage::Cacheopt f;

  // Map with least common flags between requested mapping and resource type.
  switch ((flags & L4Re::Dataspace::F::Caching_mask).raw)
    {
    case L4Re::Dataspace::F::Cacheable:
      if ((*r)->cached_mem())
        {
          f = L4::Ipc::Snd_fpage::Cached;
          break;
        }
      [[fallthrough]];
    case L4Re::Dataspace::F::Bufferable:
      if ((*r)->prefetchable())
        {
          f = L4::Ipc::Snd_fpage::Buffered;
          break;
        }
      [[fallthrough]];
    default:
      f = L4::Ipc::Snd_fpage::Uncached;
      break;
    }

  unsigned char rights = 0;
  if ((*r)->flags() & Resource::Mem_type_r)
    rights |= L4_FPAGE_RX;
  if ((*r)->flags() & Resource::Mem_type_w)
    rights |= L4_FPAGE_W;

  fp = L4::Ipc::Snd_fpage::mem(l4_trunc_size(addr, order), order,
                               rights, l4_trunc_page(spot),
                               L4::Ipc::Snd_fpage::Map,
                               f);
  return L4_EOK;
};

long
Vi::System_bus::op_map_info(L4Re::Dataspace::Rights,
                            [[maybe_unused]] l4_addr_t &start_addr,
                            [[maybe_unused]] l4_addr_t &end_addr)
{
#ifdef CONFIG_MMU
  // No constraints on MMU systems.
  return 0;
#else
  // The virtual IO dataspace spans the whole address range. Return the full
  // range so that resources are mapped 1:1.
  start_addr = 0;
  end_addr = ~static_cast<l4_addr_t>(0);
  return 1;
#endif
}

long
Vi::System_bus::op_acquire(L4Re::Inhibitor::Rights, l4_umword_t id,
                           L4::Ipc::String<> reason)
{
  // The RPC framework guarantees that reason.length >= 1 holds and that the
  // string is 0-terminated.
  inhibitor_acquire(id, std::string_view(reason.data, reason.length - 1));
  return L4_EOK;
}

long
Vi::System_bus::op_release(L4Re::Inhibitor::Rights, l4_umword_t id)
{
  inhibitor_release(id);
  return L4_EOK;
}

long
Vi::System_bus::op_next_lock_info(L4Re::Inhibitor::Rights, l4_mword_t &id,
                                  L4::Ipc::String<char> &name)
{
  ++id;
  if (id >= L4VBUS_INHIBITOR_MAX)
    return -L4_ENODEV;

  static char const *const names[] =
    {
      /* [L4VBUS_INHIBITOR_SUSPEND]  = */ "suspend",
      /* [L4VBUS_INHIBITOR_SHUTDOWN] = */ "shutdown",
      /* [L4VBUS_INHIBITOR_WAKEUP]   = */ "wakeup"
    };

  name.copy_in(names[id]);
  return L4_EOK;

}


// some internal helper functions for device RPCs
namespace {

template<typename V, typename S> inline V
rpc_get(S &ios)
{
  V v;
  if (ios.get(v))
    return v;

  L4Re::throw_error(-L4_EMSGTOOSHORT);
}

// get the HID of a device
static inline int
rpc_get_dev_hid(Vi::Device *dev, L4::Ipc::Iostream &ios)
{
  if (char const *h = dev->hid())
    ios << h;
  else
    ios << "";

  return L4_EOK;
}

// get the ADR record of a device
static inline int
rpc_get_dev_adr(Vi::Device *dev, L4::Ipc::Iostream &ios)
{
  l4_uint32_t a = dev->adr();
  if (a == l4_uint32_t(~0))
    return -L4_ENOSYS;

  ios << a;
  return L4_EOK;
}

}

Vi::Device *
Vi::System_bus::dev_from_id(l4vbus_device_handle_t dev, int err) const
{
  if (dev >= 0 && dev < static_cast<int>(_devices_by_id.size()))
    if (Vi::Device *d = _devices_by_id[dev])
      return d;

  L4Re::throw_error(err);
}

Vi::Device::iterator
Vi::System_bus::rpc_get_dev_next_iterator(Vi::Device *dev,
                                          L4::Ipc::Iostream &ios, int err) const
{
  auto current = rpc_get<l4vbus_device_handle_t>(ios);
  int depth  = rpc_get<int>(ios);
  iterator c;

  if (current == L4VBUS_NULL)
    c = dev->begin(depth);
  else
    {
      c = iterator(dev, dev_from_id(current, -L4_EINVAL), depth);

      if (c == dev->end())
        L4Re::throw_error(err);

      ++c;
    }

  if (c == dev->end())
    L4Re::throw_error(err);

  return c;
}

inline int
Vi::System_bus::rpc_device_get(Vi::Device *dev, L4::Ipc::Iostream &ios) const
{
  ios.put(dev->handle());
  ios.put(dev->get_device_info());
  return L4_EOK;
}

inline int
Vi::System_bus::rpc_get_next_dev(Vi::Device *dev, L4::Ipc::Iostream &ios,
                                 int err) const
{
  Vi::Device::iterator it = rpc_get_dev_next_iterator(dev, ios, err);
  return rpc_device_get(*it, ios);
}

int
Vi::System_bus::rpc_get_dev_by_hid(Vi::Device *dev,
                                   L4::Ipc::Iostream &ios) const
{
  auto c = rpc_get_dev_next_iterator(dev, ios, -L4_ENOENT);

  unsigned long sz;
  char const *hid = "";

  ios >> L4::Ipc::buf_in(hid, sz);

  if constexpr (0)
    printf("look for '%.*s' in %p\n", static_cast<int>(sz), hid, this);

  if (!hid || sz <= 1)
    return -L4_EINVAL;

  size_t len = strnlen(hid, sz);
  if (len == 0)
    return -L4_EINVAL;

  for (; c != end(); ++c)
    if (char const *h = c->hid())
      if (strlen(h) == len && strncmp(h, hid, len) == 0)
        return rpc_device_get(*c, ios);

  return -L4_ENOENT;
}

int
Vi::System_bus::dispatch_generic(L4vbus::Vbus::Rights obj, Vi::Device *dev,
                                 l4_uint32_t func, L4::Ipc::Iostream &ios)
{
  switch (l4vbus_subinterface(func))
    {
    case L4VBUS_INTERFACE_GENERIC:
      switch (static_cast<L4vbus_vdevice_op>(func))
        {
        case L4vbus_vdevice_hid:
        case L4vbus_vdevice_get_hid:
          return rpc_get_dev_hid(dev, ios);
        case L4vbus_vdevice_adr:
          return rpc_get_dev_adr(dev, ios);
        case L4vbus_vdevice_get_by_hid:
          return rpc_get_dev_by_hid(dev, ios);
        case L4vbus_vdevice_get_next:
          return rpc_get_next_dev(dev, ios, -L4_ENODEV);
        case L4vbus_vdevice_get:
          return rpc_device_get(dev, ios);

        case L4vbus_vdevice_get_resource:
          ios.put(dev->get_resource_info(rpc_get<unsigned>(ios)));
          return L4_EOK;

        case L4vbus_vdevice_is_compatible:
            {
              unsigned long sz;
              char const *cid = 0;
              ios >> L4::Ipc::buf_in(cid, sz);
              if (sz == 0)
                return -L4_EMSGTOOSHORT;
              return dev->match_cid(cxx::String(cid, strnlen(cid, sz))) ? 1 : 0;
            }

        case L4vbus_vdevice_create_device:
          return rpc_create_device(obj, dev, ios);
        case L4vbus_vdevice_add_device:
          return rpc_add_device(obj, dev, ios);

        default: return -L4_ENOSYS;
        }

    case L4VBUS_INTERFACE_PM:
      switch (func)
        {
        case L4VBUS_PM_OP_SUSPEND:
          return dev->pm_suspend();

        case L4VBUS_PM_OP_RESUME:
          return dev->pm_resume();

        default: return -L4_ENOSYS;
        }

    default:
      break;
    }

  for (auto const &i: *dev->features())
    {
      int e = i->dispatch(obj & L4_CAP_FPAGE_RS, func, ios);
      if (e != -L4_ENOSYS)
        return e;
    }

  return -L4_ENOSYS;
}

/**
 * Get the vbus whose capability was sent as the item of the message.
 *
 * \return The vbus or nullptr if there is no item or if it does not refer to
 *         a vbus of this io instance.
 */
Vi::System_bus *
Vi::System_bus::rpc_get_vbus(L4::Ipc::Iostream &ios)
{
  L4::Ipc::Snd_fpage fp;
  ios >> fp;

  // The kernel only passes the label if the capability refers to an IPC gate
  // of io. The label is the server object.
  if (!fp.id_received())
    return nullptr;

  return dynamic_cast<System_bus *>(L4::Basic_registry::find(fp.data()));
}

int
Vi::System_bus::rpc_create_device(L4vbus::Vbus::Rights obj, Vi::Device *parent,
                                  L4::Ipc::Iostream &ios)
{
  if (!(obj & L4_CAP_FPAGE_S))
    return -L4_EPERM;

  int type = rpc_get<int>(ios);

  char name_buf[L4VBUS_DEV_NAME_LEN] = "dynamic";
  unsigned long name_len = sizeof(name_buf);
  ios >> L4::Ipc::str_cp_in(name_buf, name_len);
  if (name_len == 0 || name_len >= L4VBUS_DEV_NAME_LEN)
    return -L4_EINVAL;  // at least one terminating NULL char expected
  auto name = cxx::String(name_buf, name_len - 1);

  Vi::Device *dev;
  if (int err = create_device(parent, type, name, &dev); err < 0)
    return err;

  ios << dev->handle();
  return L4_EOK;
}

int
Vi::System_bus::rpc_add_device(L4vbus::Vbus::Rights obj, Vi::Device *parent,
                               L4::Ipc::Iostream &ios)
{
  if (!(obj & L4_CAP_FPAGE_S))
    return -L4_EPERM;

  auto src_handle = rpc_get<l4vbus_device_handle_t>(ios);
  System_bus *src_bus = rpc_get_vbus(ios);
  if (!src_bus)
    return -L4_EINVAL;

  Vi::Device *src = src_bus->dev_from_id(src_handle, -L4_ENODEV);

  Vi::Device *dev;
  if (int err = add_device(parent, src, &dev); err < 0)
    return err;

  ios << dev->handle();
  return L4_EOK;
}

l4_msgtag_t
Vi::System_bus::op_dispatch(l4_utcb_t *utcb, l4_msgtag_t tag,
                            L4vbus::Vbus::Rights obj)
{
  L4::Ipc::Iostream ios(utcb);
  ios.Istream::tag() = tag;

  Vi::Device *dev = dev_from_id(rpc_get<l4vbus_device_handle_t>(ios),
                                -L4_ENODEV);
  l4_uint32_t func = rpc_get<l4_uint32_t>(ios);
  return ios.prepare_ipc(dispatch_generic(obj, dev, func, ios));
}

int
Vi::System_bus::Vbus_feature::dispatch(l4_umword_t, l4_uint32_t func,
                                       L4::Ipc::Iostream &ios)
{
  switch (func)
    {
    case L4vbus_vbus_request_resource:
      return _bus->request_resource(ios);
    case L4vbus_vbus_assign_dma_domain:
      return _bus->assign_dma_domain(ios);
    default:
      return -L4_ENOSYS;
    }
}

Vi::Vbus_event_source::Vbus_event_source()
{
  buffer_ds = L4Re::chkcap(L4Re::Util::make_unique_del_cap<L4Re::Dataspace>(),
                           "allocate event-buffer data-space capability");

  L4Re::chksys(L4Re::Env::env()->mem_alloc()->alloc(L4_PAGESIZE,
                                                    buffer_ds.get()),
               "allocate event-buffer data-space");

  L4Re::chksys(buffer.attach(buffer_ds.get(), L4Re::Env::env()->rm()),
               "attach event-buffer data-space");

  _ds = buffer_ds.get();
}

Vi::Vbus_event_source::~Vbus_event_source()
{
  buffer.detach(L4Re::Env::env()->rm());
}

Io_irq_pin::Msi_src *
Vi::System_bus::find_msi_src(Msi_src_info si)
{
  if (si.is_dev_handle())
    {
      Vi::Device *dev = dev_from_id(si.dev_handle(), -L4_EINVAL);
      if (Vi::Msi_src_feature *msi = dev->find_feature<Vi::Msi_src_feature>())
        return msi->msi_src();
    }
  else if (si.query() != Msi_src_info::Query_none)
    return Vi::Device::find_msi_src(si);

  d_printf(DBG_ALL, "%s: device has no MSI support\n", __func__);
  return nullptr;
}

/**
 * \brief Send device notification to client.
 *
 * \param dev device the notification is originating from.
 * \param type event type to be sent, see event_enums.h for types.
 * \param event event ID.
 * \param value value for the event.
 * \param syn trigger an IRQ for the event if true.
 */
bool
Vi::System_bus::dev_notify(Vi::Device const *dev, unsigned type,
                           unsigned event, unsigned value, bool syn)
{
  Vi::Vbus_event_source::Event ev;
  ev.time = l4_kip_clock(l4re_kip());
  ev.payload.type = type;
  ev.payload.code = event;
  ev.payload.value = value;
  ev.payload.stream_id = dev->handle();

  return Vi::Vbus_event_source::put(ev, syn);
}

int
Vi::System_bus::get_stream_info_for_id(l4_umword_t dev_id,
                                       L4Re::Event_stream_info *info)
{
  Vi::Device *dev = dev_from_id(dev_id, -L4_ENOSYS);
  Io::Event_source_infos const *_info = dev->get_event_infos();
  if (!_info)
    return -L4_ENOSYS;

  *info = _info->info;
  return 0;
}

int
Vi::System_bus::get_stream_state_for_id(l4_umword_t dev_id,
                                        L4Re::Event_stream_state *state)
{
  Vi::Device *dev = dev_from_id(dev_id, -L4_ENOSYS);
  Io::Event_source_infos const *_info = dev->get_event_infos();
  if (!_info)
    return -L4_ENOSYS;

  *state = _info->state;
  return 0;
}

void
Vi::System_bus::inhibitor_signal(l4_umword_t id)
{
  // FIXME: need a subscribed flag!
  // only signal if this inhibitor is actually acquired
  if (!inhibitor_acquired(id))
    return;

  Vi::Vbus_event_source::Event ev;
  ev.time = l4_kip_clock(l4re_kip());
  ev.payload.type = L4RE_EV_PM;
  ev.payload.code = id;
  ev.payload.value = 1;
  ev.payload.stream_id = _handle;

  put(ev);
}

/**
 * Make a device usable that was added to the vbus.
 *
 * Assign device handles and allocate resources. The resources of a device that
 * is added at runtime must fit into the vbus, see resources_fit(). During
 * configuration, conflicting resources are only reported.
 */
void
Vi::System_bus::device_added(Device *dev)
{
  assign_handles(dev);
  attach_device(dev);
}

/**
 * Assign handles to `dev` and its child devices that do not have one yet.
 *
 * Handles are assigned in depth-first order to the device and all of its
 * child devices that do not have a handle yet.
 */
void
Vi::System_bus::assign_handles(Device *dev)
{
  if (dev->depth() > L4VBUS_MAX_DEPTH)
    return;

  assign_handle(dev);

  if (dev->depth() == L4VBUS_MAX_DEPTH)
    return;

  for (auto d = dev->begin(L4VBUS_MAX_DEPTH - dev->depth()); d != end(); ++d)
    assign_handle(*d);
}

/// Assign a handle to `dev` if it does not have one yet.
void
Vi::System_bus::assign_handle(Device *dev)
{
  if (dev->handle() >= 0)
    return;

  dev->set_handle(_devices_by_id.size());
  _devices_by_id.push_back(dev);
}

/**
 * Check if the resources of a new device fit into the vbus.
 *
 * Resources cannot be removed from a vbus. Thus the resources of a device
 * that is added at runtime must be checked before the device is added to the
 * vbus. The resources of the device and of its children must neither conflict
 * with the resources on the vbus nor with each other.
 *
 * \param dev  The new device. It is not part of the vbus yet.
 */
bool
Vi::System_bus::resources_fit(Device const *dev) const
{
  /*
   * Only resources that are requested from a Root_bus_rs end up in the vbus
   * resource set. Others, e.g. GPIOs, are handled by their own root resource
   * space. Virtual devices do not provide resources, so all requests of the
   * new device reach the root resources of the vbus. The lookup follows
   * Device::request_child_resource().
   */
  auto is_bus_resource = [this](Resource *r)
    {
      for (bool exact : {true, false})
        for (auto const &br : *resources())
          {
            if (!br || br->disabled() || !br->provided()
                || !br->compatible(r, exact))
              continue;

            return dynamic_cast<Root_bus_rs *>(br->provided()) != nullptr;
          }

      return false;
    };

  // The resources of the device may also conflict with each other.
  Resource_set rs = _resources;
  auto fits = [&](Device const *d)
    {
      for (auto const &r : *d->resources())
        {
          if (!r || r->empty() || r->disabled() || !is_bus_resource(r.get()))
            continue;

          if (!add_resource_to_set(&rs, r))
            return false;
        }

      return true;
    };

  if (!fits(dev))
    return false;

  for (auto d = dev->begin(L4VBUS_MAX_DEPTH); d != dev->end(); ++d)
    if (!fits(*d))
      return false;

  return true;
}

/**
 * Request the resources of a device and its child devices and allocate their
 * MSIs.
 *
 * \param dev  The new device. It is part of the vbus already.
 */
void
Vi::System_bus::attach_device(Device *dev)
{
  dev->request_resources();
  dev->request_child_resources();
  dev->allocate_pending_resources();
}

/// Is the hardware device `hw` accessible through a device on the vbus?
bool
Vi::System_bus::has_hw_device(Hw::Device const *hw) const
{
  for (auto d = begin(L4VBUS_MAX_DEPTH); d != end(); ++d)
    if (d->hw_device() == hw)
      return true;

  return false;
}

/**
 * Create a new device on the vbus.
 *
 * Only virtual PCI root bridges can be created.
 *
 * \param      parent   Parent of the new device.
 * \param      type     Type of the new device, see #l4vbus_device_type.
 * \param[out] new_dev  The new device.
 *
 * \retval 0            Success.
 * \retval -L4_EINVAL   Unknown type or `parent` cannot have the new device as
 *                      child.
 * \retval -L4_EPERM    The vbus is a static vbus.
 * \retval -L4_ENOMEM   The object quota of the vbus is exhausted.
 */
int
Vi::System_bus::create_device(Device *parent, int type, cxx::String name,
                              Device **new_dev)
{
  if (!_dev_quota)
    return -L4_EPERM;

  char const *dev_class;
  switch (type)
    {
    case L4VBUS_DEVICE_TYPE_PCI_BUS:
      dev_class = "PCI_bus";
      break;
    case L4VBUS_DEVICE_TYPE_PCI_BUS_IDENT:
      dev_class = "PCI_bus_ident";
      break;
    default:
      return -L4_EINVAL;
    }

  Lease obj_lease = _dev_quota->take(1);
  if (!obj_lease)
    return -L4_ENOMEM;

  // Same as Io.Vi.PCI_bus() in the Lua configuration. Fails if io was built
  // without PCI support.
  std::unique_ptr<Device> dev(Dev_factory::create(dev_class));
  if (!dev)
    return -L4_EINVAL;

  dev->name(name);
  dev->set_lease(std::move(obj_lease));

  Device *d = dev.get();
  if (int err = parent->add_child(std::move(dev)); err < 0)
    return err;

  *new_dev = d;
  return 0;
}

/**
 * Add a copy of a device of another vbus.
 *
 * Only PCI devices can be added to a virtual PCI root bridge.
 *
 * \param      parent   Parent of the new device.
 * \param      src      Device to copy.
 * \param[out] new_dev  The new device.
 *
 * \retval 0            Success.
 * \retval -L4_EINVAL   `src` cannot be copied or `parent` cannot have the
 *                      copy as child.
 * \retval -L4_EEXIST   The hardware device of `src` is on the vbus already.
 * \retval -L4_EBUSY    The resources of `src` conflict with the resources of
 *                      the vbus.
 * \retval -L4_ENOSPC   The PCI bus is full.
 * \retval -L4_EPERM    The vbus is a static vbus.
 * \retval -L4_ENOMEM   The object quota of the vbus is exhausted.
 */
int
Vi::System_bus::add_device(Device *parent, Device const *src, Device **new_dev)
{
  std::unique_ptr<Device> copy;
  if (int err = copy_device(src, &copy); err < 0)
    return err;

  Device *d = copy.get();
  if (int err = parent->add_child(std::move(copy)); err < 0)
    return err;

  *new_dev = d;
  return 0;
}

/**
 * Create a copy of a device of another vbus for this vbus.
 *
 * \param      src   Device to copy.
 * \param[out] copy  The copy. It is not part of the vbus yet.
 *
 * \retval 0            Success.
 * \retval -L4_EINVAL   `src` cannot be copied.
 * \retval -L4_EEXIST   The hardware device of `src` is on the vbus already.
 * \retval -L4_EBUSY    The resources of `src` conflict with the resources of
 *                      the vbus.
 * \retval -L4_EPERM    The vbus is a static vbus.
 * \retval -L4_ENOMEM   The object quota of the vbus is exhausted.
 */
int
Vi::System_bus::copy_device(Device const *src,
                            std::unique_ptr<Device> *copy) const
{
  if (!_dev_quota)
    return -L4_EPERM;

  // A device must not show up twice on the same vbus.
  if (Hw::Device *hw = src->hw_device(); hw && has_hw_device(hw))
    return -L4_EEXIST;

  Lease obj_lease = _dev_quota->take(1);
  if (!obj_lease)
    return -L4_ENOMEM;

  std::unique_ptr<Device> c = src->clone();
  if (!c)
    return -L4_EINVAL;

  c->set_lease(std::move(obj_lease));

  if (!resources_fit(c.get()))
    return -L4_EBUSY;

  // The device is on more than one vbus on purpose. So there is no need for
  // a warning about it.
  c->hw_device()->set_multi_vbus_dev();

  *copy = std::move(c);
  return 0;
}
