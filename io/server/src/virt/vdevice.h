/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <l4/sys/types.h>
#include <l4/cxx/avl_set>
#include <string>
#include <vector>
#include <l4/cxx/ipc_stream>
#include <l4/vbus/vbus_types.h>

#include "device.h"
#include "irqs.h"
#include "event_source.h"
#include "quota.h"
#include <cassert>

namespace Hw {
class Dev_feature;
class Device;
}

class Resource;

namespace Vi {

class Device;

class Dev_feature
{
public:
  virtual bool match_hw_feature(Hw::Dev_feature const *) const = 0;
  virtual int dispatch(l4_umword_t obj, l4_uint32_t func, L4::Ipc::Iostream &ios) = 0;
  virtual Device *host() const = 0;
  virtual void set_host(Device *d) = 0;
  virtual l4_uint32_t interface_type() const = 0;

protected:
  virtual ~Dev_feature() = default;
};

class Msi_src_feature : public Dev_feature
{
public:
  virtual Io_irq_pin::Msi_src *msi_src() const = 0;

protected:
  ~Msi_src_feature() = default;
};


class Device : public Generic_device, public Device_tree_mixin<Device>
{
public:
  typedef Device_tree_mixin<Device>::iterator iterator;
  using Device_tree_mixin<Device>::begin;
  using Device_tree_mixin<Device>::end;

  virtual char const *type_name() const
  { return "virtual device"; }

  typedef std::vector<std::shared_ptr<Dev_feature>> Feature_list;

  Feature_list const *features() const { return &_features; }

  void add_feature(std::shared_ptr<Dev_feature> const &f)
  {
    f->set_host(this);
    _features.push_back(f);
  }

  template< typename FT >
  FT *find_feature()
  {
    for (Feature_list::const_iterator i = _features.begin();
	 i != _features.end(); ++i)
      if (FT *r = dynamic_cast<FT*>(i->get()))
	return r;

    return 0;
  }


  virtual l4_uint32_t adr() const
  { return l4_uint32_t(~0); }

  virtual ~Device()
  {}

  char const *name() const override
  { return _name.c_str(); }

  bool name(cxx::String const &n)
  {
    _name = std::string(n.start(), n.end());
    return true;
  }

  bool resource_allocated(Resource const *) const override;

  virtual int add_filter(cxx::String const &, cxx::String const &)
  { return -ENODEV; }

  virtual int add_filter(cxx::String const &, unsigned long long)
  { return -ENODEV; }

  virtual int add_filter(cxx::String const &, unsigned long long, unsigned long long)
  { return -ENODEV; }

  Device *parent() const override { return _dt.parent(); }
  Device *children() const override { return _dt.children(); }
  Device *next() const override { return _dt.next(); }
  int depth() const override { return _dt.depth(); }

  int add_child(std::unique_ptr<Device> &&c) override;

  /**
   * Notification that a device was added to the tree below this device.
   *
   * Called on the root device of the tree whenever a device is added
   * somewhere in the tree. The device may have child devices already.
   */
  virtual void device_added(Device *)
  {}

  virtual Io::Event_source_infos const *get_event_infos() const
  { return 0; }

  virtual bool dev_notify(Device const *, unsigned, unsigned, unsigned, bool)
  { assert (false); return false; }

  bool notify(unsigned type, unsigned event, unsigned value, bool syn)
  { return get_root()->dev_notify(this, type, event, value, syn); }

  virtual Io_irq_pin::Msi_src *find_msi_src(Msi_src_info si);

  /**
   * Create a copy of this device for another vbus.
   *
   * The copy has the same name, resources and filters as this device. Its
   * features are created anew because they hold state of the vbus. Child
   * devices are not copied.
   *
   * \return The copy or nullptr if this kind of device cannot be copied.
   */
  virtual std::unique_ptr<Device> clone() const
  { return nullptr; }

  /**
   * Set the quota lease that accounts for this device.
   *
   * The lease is returned to its quota when the device is destroyed.
   */
  void set_lease(Lease lease)
  { _lease = std::move(lease); }

  /**
   * Get the hardware device that is accessed through this device.
   *
   * \return The hardware device or nullptr if this device does not give
   *         access to a hardware device.
   */
  virtual Hw::Device *hw_device() const
  { return nullptr; }

  Device() : _name("(noname)") {}

  void dump(int indent) const override;

  l4vbus_device_handle_t handle() const { return _handle; }
  void set_handle(l4vbus_device_handle_t h) { _handle = h; }

  l4vbus_device_t get_device_info() const;
  l4vbus_resource_t get_resource_info(unsigned index) const;

protected:
  /**
   * Copy the resources of this device for a copy of this device.
   *
   * Virtual resources that wrap a hardware resource hold state of the vbus,
   * e.g. the virtual IRQ number of an MSI. They are created anew by the
   * Resource_factory. All other resources are shared.
   */
  Resource_list copy_resources() const;

  Device *get_root()
  {
    Device *d;
    for (d = this; d->parent(); d = d->parent())
      ;
    return d;
  }

  std::string _name;
  int _handle = -1;

private:
  Feature_list _features;
  Lease _lease;
};

}
