/*
 * Copyright (C) 2010-2020 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include "vpci.h"

namespace Vi {

/**
 * A basic virtual PCI bridge.
 *
 * This class is the base for virtual Host-to-PCI bridges, for virtual
 * PCI-to-PCI bridges, and also for this such as virtual PCI-to-Cardbus bridges.
 */
class Pci_bridge : public Device
{
public:
  class Dev
  {
  public:
    enum { Fns = 8 };

  private:
    Pci_dev *_fns[Fns];

  public:
    Dev();

    /// Is no function of the device in use?
    bool empty() const;

    /**
     * Add a function at the first unused function number.
     *
     * \retval >= 0        Function number.
     * \retval -L4_ENOSPC  All function numbers are in use.
     */
    int add_fn(Pci_dev *f);
    void sort_fns();

    Pci_dev *fn(unsigned f) const { return _fns[f]; }
    void fn(unsigned f, Pci_dev *fn) { _fns[f] = fn; }

    /// Does `od` belong to the same physical device as our functions?
    bool cmp(Pci_dev const *od) const;
  };

  class Bus
  {
  public:
    enum { Devs = 32 };

  private:
    Dev _devs[Devs];

  public:
    Dev const *dev(unsigned slot) const { return &_devs[slot]; }
    Dev *dev(unsigned slot) { return &_devs[slot]; }

    /**
     * Add a PCI function to the bus.
     *
     * The function is added to the device that holds other functions of the
     * same physical device. Otherwise it is placed into the first empty
     * device slot.
     *
     * \retval 0            Success.
     * \retval -L4_ENOSPC   No device slot or function number is available.
     */
    int add_fn(Pci_dev *d, unsigned *slot, unsigned *fn);

    /**
     * Add a PCI function at a fixed device slot and function number.
     *
     * \retval 0            Success.
     * \retval -L4_EEXIST   The function number is in use already.
     */
    int add_fn_at(Pci_dev *d, unsigned slot, unsigned fn);

    /**
     * Remove a PCI function from the bus.
     */
    void remove_fn_at(unsigned slot, unsigned fn);

    /**
     * Get the highest empty device slot.
     *
     * \retval >=0          The slot number.
     * \retval -L4_ENOSPC   All device slots are in use.
     */
    int highest_empty_slot() const;
  };

  Pci_bridge() : _free_dev(0), _primary(0), _secondary(0), _subordinate(0) {}

protected:
  Bus _bus;
  unsigned _free_dev;
  union
  {
    struct
    {
      l4_uint32_t _primary:8;
      l4_uint32_t _secondary:8;
      l4_uint32_t _subordinate:8;
      l4_uint32_t _lat:8;
    };
    l4_uint32_t _bus_config;
  };

public:

  void primary(unsigned char v) { _primary = v; }
  void secondary(unsigned char v) { _secondary = v; }
  void subordinate(unsigned char v) { _subordinate = v; }
  Pci_dev *child_dev(unsigned bus, unsigned char dev, unsigned char fn);

  /**
   * Add a PCI device to the bus of the bridge.
   *
   * \retval 0            Success.
   * \retval -L4_EINVAL   The device is not a PCI device.
   * \retval -L4_ENOSPC   The bus is full.
   */
  int add_child(std::unique_ptr<Device> d) override;

  /**
   * Add a PCI device at a fixed device slot and function number.
   *
   * \param d   The device.
   * \param vp  The PCI function of the device.
   * \param dn  Device slot on the bus of the bridge.
   * \param fn  Function number.
   *
   * \retval 0            Success.
   * \retval -L4_EEXIST   The function number of the slot is in use already.
   */
  int add_child_fixed(std::unique_ptr<Device> d, Pci_dev *vp, unsigned dn,
                      unsigned fn);

  Pci_bridge *find_bridge(unsigned bus);

};

}
