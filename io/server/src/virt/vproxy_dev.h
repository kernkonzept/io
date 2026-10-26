/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#pragma once

#include "vdevice.h"
#include "hw/hw_device.h"
#include "hw/hw_device_client.h"

namespace Vi {

class Proxy_dev : public Device, public Hw::Device_client
{
public:
  explicit Proxy_dev(Hw::Device *d);
  ~Proxy_dev();

  std::unique_ptr<Device> clone() const override;
  Hw::Device *hw_device() const override { return _hwd; }

  char const *type_name() const override
  { return "proxy device"; }

  void dump(int indent) const override { Device::dump(indent); }
  bool check_conflict(Hw::Device_client const *other) const override
  {
    if (Proxy_dev const *p = dynamic_cast<Proxy_dev const *>(other))
      return p->_hwd == _hwd;
    return false;
  }

  std::string get_full_name() const override { return get_full_path(); }
  void notify(unsigned type, unsigned event, unsigned value) override
  { Device::notify(type, event, value, true); }

  char const *hid() const override { return _hwd->hid(); }

  virtual bool match_cid(cxx::String const &s) const override
  { return _hwd->match_cid(s); }

  Io::Event_source_infos const *get_event_infos() const override
  { return _hwd->get_event_infos(); }

private:
  Proxy_dev(Hw::Device *d, Resource_list const &resources);

  Hw::Device *_hwd;
};

}
