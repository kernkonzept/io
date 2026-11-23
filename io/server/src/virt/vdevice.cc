/*
 * (c) 2010 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *          Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#include "vdevice.h"

#include <typeinfo>
#include <cstring>
#include <cstdio>

#include "device.h"
#include "vbus_factory.h"
#include <l4/vbus/vbus_types.h>
#include <l4/re/error_helper>

void
Vi::Device::dump(int indent) const
{
  printf("%*.s%s: [%s]\n", indent, " ", name(), type_name());
}

int
Vi::Device::add_child(std::unique_ptr<Device> &&c)
{
  Device *d = c.get();
  int ret = Device_tree_mixin<Device>::add_child(std::move(c));
  if (ret < 0)
    return ret;

  get_root()->device_added(d);
  return ret;
}

bool
Vi::Device::resource_allocated(Resource const *r) const
{
  if (!parent())
    return false;

  return parent()->resource_allocated(r);
}

l4vbus_resource_t
Vi::Device::get_resource_info(unsigned index) const
{
  auto *resources = this->resources();

  if (index >= resources->size())
    L4Re::throw_error(-L4_ENOENT);

  Resource *r = resources->at(index).get();
  l4vbus_resource_t res;
  res.start = r->start();
  res.end = r->end();
  res.type = r->type();
  res.flags = r->vbus_flags();
  res.provider = r->provider_device_handle();
  res.id = r->id();
  return res;

}

l4vbus_device_t
Vi::Device::get_device_info() const
{
  l4vbus_device_t inf;
  inf.num_resources = resources()->size();
  if (hid())
    {
      strncpy(inf.name, name(), sizeof(inf.name) - 1);
      inf.name[sizeof(inf.name) - 1] = 0;
    }
  else
    *inf.name = 0;
  inf.type = 0;

  for (auto const &i: _features)
    inf.type |= i->interface_type();

  inf.flags = 0;
  if (children())
    inf.flags |= L4VBUS_DEVICE_F_CHILDREN;

  return inf;
}

Resource_list
Vi::Device::copy_resources() const
{
  Resource_list copies;
  for (auto const &r : *resources())
    {
      std::shared_ptr<Resource> c = Resource_factory::match(r);
      copies.push_back(c ? c : r);
    }

  return copies;
}

Io_irq_pin::Msi_src *
Vi::Device::find_msi_src(Msi_src_info si)
{
  for (Vi::Device *d = children(); d; d = d->next())
    if (Io_irq_pin::Msi_src *s = d->find_msi_src(si))
      return s;
  return nullptr;
}
