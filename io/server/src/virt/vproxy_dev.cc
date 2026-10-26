/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "vproxy_dev.h"
#include "vbus_factory.h"

namespace {

/// Get the resources of a hardware device for a virtual device.
Resource_list
virtual_resources(Hw::Device const *d)
{
  Resource_list resources;
  for (auto const &i: *d->resources())
    {
      if (!i)
        continue;

      if (i->disabled() || i->internal())
        continue;

      std::shared_ptr<Resource> vr = Vi::Resource_factory::match(i);
      if (!vr)
        vr = i;

      resources.push_back(vr);
    }

  return resources;
}

}

Vi::Proxy_dev::Proxy_dev(Hw::Device *d)
: Proxy_dev(d, virtual_resources(d))
{}

Vi::Proxy_dev::Proxy_dev(Hw::Device *d, Resource_list const &resources)
: _hwd(d)
{
  d->add_client(this);
  // suck features from real dev
  for (auto const &i: *d->features())
    {
      std::shared_ptr<Vi::Dev_feature> vf = Vi::Feature_factory::match(i);
      if (vf)
        add_feature(vf);
    }

  for (auto const &r: resources)
    add_resource(r);
}

Vi::Proxy_dev::~Proxy_dev()
{
  _hwd->remove_client(this);
}

std::unique_ptr<Vi::Device>
Vi::Proxy_dev::clone() const
{
  // The features hold state of the vbus, e.g. the virtual PCI config space.
  // So the copy gets new features from the hardware device.
  std::unique_ptr<Proxy_dev> copy(new Proxy_dev(_hwd, copy_resources()));
  copy->name(name());
  return copy;
}

namespace {
  static Vi::Dev_factory_t<Vi::Proxy_dev, Hw::Device> __ghwdf;
}
