/*
 * Copyright (C) 2010-2021, 2023-2025 Kernkonzept GmbH.
 * Author(s): Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *            Alexander Warg <warg@os.inf.tu-dresden.de>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include "pci-cfg.h"
#include <hw/hw_device.h>
#include <irqs.h>

namespace Hw { namespace Pci {

class Bridge_if;

/**
 * Print a message about the PCI function at `addr`, see d_vprintf().
 *
 * The function is identified by its segment, bus, device and function
 * number.
 *
 * \param level    Debug level of the message.
 * \param segment  PCI segment of the function.
 * \param addr     Config space address of the function.
 * \param fmt      Format of the message, without the trailing newline.
 * \param args     Arguments for `fmt`.
 */
inline void
vprint(unsigned level, unsigned segment, Cfg_addr addr, char const *fmt,
       va_list args)
{
  if (!dlevel(level))
    return;

  char bdf[sizeof("ssss:bb:dd.f")];
  snprintf(bdf, sizeof(bdf), "%04x:%02x:%02x.%x",
           static_cast<l4_uint16_t>(segment), addr.bus(), addr.dev(),
           addr.fn());
  d_vprintf(level, bdf, fmt, args);
}

/**
 * Print an error message about the PCI function at `addr`, see vprint().
 *
 * For a function without a Hw::Pci::If, such as one that the PCI scan
 * ignores. A function with one uses If::error().
 */
inline void __attribute__((format(printf, 3, 4)))
error(unsigned segment, Cfg_addr addr, char const *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  vprint(DBG_ERR, segment, addr, fmt, args);
  va_end(args);
}

/// Print a warning about the PCI function at `addr`, see error().
inline void __attribute__((format(printf, 3, 4)))
warn(unsigned segment, Cfg_addr addr, char const *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  vprint(DBG_WARN, segment, addr, fmt, args);
  va_end(args);
}

/**
 * Abstract interface of a generic PCI device
 */
class If : public virtual Dev_feature
{
public:
  virtual Resource *bar(int) const = 0;
  virtual Resource *rom() const = 0;
  virtual bool supports_msi() const = 0;

  virtual int cfg_read(l4_uint32_t reg, l4_uint32_t *value, Cfg_width) = 0;
  virtual int cfg_write(l4_uint32_t reg, l4_uint32_t value, Cfg_width) = 0;

  virtual l4_uint32_t vendor_device_ids() const = 0;
  virtual l4_uint32_t class_rev() const = 0;
  virtual l4_uint32_t subsys_vendor_ids() const = 0;
  virtual l4_uint32_t recheck_bars(unsigned decoders) = 0;
  virtual l4_uint32_t checked_cmd_read() = 0;
  virtual l4_uint16_t checked_cmd_write(l4_uint16_t mask, l4_uint16_t cmd) = 0;
  virtual bool enable_rom() = 0;

  virtual void enable_bus_master() = 0;

  virtual unsigned segment_nr() const = 0;
  virtual unsigned bus_nr() const = 0;
  virtual unsigned devfn() const = 0;
  unsigned device_nr() const { return devfn() >> 3; }
  unsigned function_nr() const { return devfn() & 7; }
  virtual unsigned phantomfn_bits() const = 0;
  virtual Config_space *config_space() const = 0;

  virtual Bridge_if *bridge() const = 0;
  virtual Hw::Device *host() const = 0;
  virtual Io_irq_pin::Msi_src *get_msi_src() = 0;

  virtual ~If() = 0;

  Cfg_addr cfg_addr(unsigned reg = 0) const
  { return Cfg_addr(bus_nr(), device_nr(), function_nr(), reg); }

  Config config(unsigned reg = 0) const
  { return Config(cfg_addr(reg), config_space()); }

  /**
   * Print an error message about this function, see Hw::Pci::vprint().
   *
   * \param fmt  Format of the message, without the trailing newline, followed
   *             by its arguments.
   */
  void __attribute__((format(printf, 2, 3))) error(char const *fmt, ...) const
  {
    va_list args;
    va_start(args, fmt);
    vprint(DBG_ERR, segment_nr(), cfg_addr(), fmt, args);
    va_end(args);
  }

  /// Print a warning about this function, see error().
  void __attribute__((format(printf, 2, 3))) warn(char const *fmt, ...) const
  {
    va_list args;
    va_start(args, fmt);
    vprint(DBG_WARN, segment_nr(), cfg_addr(), fmt, args);
    va_end(args);
  }
};

inline If::~If() = default;

/**
 * DMA requester ID of a PCI device.
 *
 * Some bridges may take the ownership of some or all memory transactions of a
 * device. This applies to MSI writes as well. So we not only store the ID
 * itself but also the nature of their origin so that platform code can take
 * the appropriate action.
 */
struct Dma_requester_id
{
  enum class Type : unsigned char
  {
    /**
     * Invalid DMA requester ID.
     */
    None,

    /**
     * Original requester ID of a device.
     *
     * Represents one requester ID of a device. Note that some devices have
     * phantom functions. In this case, multiple distinct Dma_requester_id's
     * will be enumerated.
     */
    Source,

    /**
     * Alias DMA requester ID.
     *
     * PCIe-to-PCI(-X) bridges may alias transactions of an originating
     * device on the bus. The upstream bridges and the IOMMU must thus be
     * prepared to see different device or function numbers for the same
     * device.
     */
    Alias,

    /**
     * DMA requester ID rewrite.
     *
     * Legacy PCI bridges take the ownership of all downstream devices.
     * Effectively, all downstream IDs are rewritten to the bridge requester
     * ID.
     */
    Rewrite
  };

  l4_uint32_t addr = 0;
  Type type = Type::None;

  CXX_BITFIELD_MEMBER(16, 31, segment,  addr);
  CXX_BITFIELD_MEMBER( 8, 15, bus,      addr);
  CXX_BITFIELD_MEMBER( 3,  7, dev,      addr);
  CXX_BITFIELD_MEMBER( 0,  2, fn,       addr);
  CXX_BITFIELD_MEMBER( 0,  7, devfn,    addr);

  constexpr Dma_requester_id() = default;
  constexpr Dma_requester_id(Type t, unsigned segment, unsigned bus,
                             unsigned devfn)
  : addr(segment << 16 | bus << 8 | devfn), type(t)
  {}

  static constexpr Dma_requester_id source(unsigned segment, unsigned bus,
                                    unsigned devfn)
  { return Dma_requester_id(Type::Source, segment, bus, devfn); }

  static constexpr Dma_requester_id alias(unsigned segment, unsigned bus,
                                          unsigned devfn)
  { return Dma_requester_id(Type::Alias, segment, bus, devfn); }

  static constexpr Dma_requester_id rewrite(unsigned segment, unsigned bus,
                                            unsigned devfn)
  { return Dma_requester_id(Type::Rewrite, segment, bus, devfn); }

  operator bool() const { return type != Type::None; }
  bool is_source() const { return type == Type::Source; }
  bool is_alias() const { return type == Type::Alias; }
  bool is_rewrite() const { return type == Type::Rewrite; }

  char const *as_cstr() const
  {
    switch (type)
      {
        case Type::None:    return "none";
        case Type::Source:  return "source";
        case Type::Alias:   return "alias";
        case Type::Rewrite: return "rewrite";
        default:            return "?";
      }
  }
};

/**
 * Abstract interface for PCI source id translation.
 *
 * The translation of PCI requester IDs towards the MSI controller is
 * architecture and platform specific.
 */
struct Platform_adapter_if
{
  virtual ~Platform_adapter_if() = default;

  /**
   * Translate a generic PCI device to a MSI source id.
   */
  virtual int translate_msi_src(If *dev, l4_uint64_t *si) = 0;

  /**
   * Translate a generic DMA requester ID to a platform specific DMA source id.
   */
  virtual int translate_dma_src(Dma_requester_id rid, l4_uint64_t *si) const = 0;

  /**
   * Is the DMA requester behind an IOMMU?
   *
   * A requester which is not behind an IOMMU uses physical DMA addresses.
   */
  virtual bool has_iommu(Dma_requester_id rid) const = 0;

  /**
   * Map the MSI controller for a generic PCI device.
   */
  virtual int map_msi_src(If *dev, l4_uint64_t msi_addr_phys,
                          l4_uint64_t *msi_addr_iova) = 0;

  /**
   * Enumerate reserved memory regions for a PCI device.
   *
   * Will be called for each possible DMA alias of a device.
   *
   * \param dev The PCI device whose reservations should be returned.
   * \param rid The DMA requester ID of the device.
   * \param cb  Invoked callback for each reserved memory region.
   */
  virtual int pci_enum_dma_reservations(If *dev, Dma_requester_id rid,
                                        Dma_domain_if::Resv_cb cb) const = 0;
};

class Bridge_if : public Platform_adapter_if
{
protected:
  ~Bridge_if() = default;

public:
  virtual Bridge_if *parent_bridge() const = 0;
  virtual unsigned alloc_bus_number() = 0;
  virtual bool check_bus_number(unsigned bus) = 0;
  virtual bool enable_ari_forwarding() = 0;
  virtual bool ari_forwarding_enabled() const = 0;
  virtual unsigned segment() const = 0;
  virtual Dma_requester_id dma_alias() const = 0;

  bool is_root_bridge() const
  { return parent_bridge() == nullptr; }
};

class Transparent_msi
{
public:
  virtual l4_uint32_t filter_cmd_read(l4_uint32_t cmd) = 0;
  virtual l4_uint16_t filter_cmd_write(l4_uint16_t cmd, l4_uint16_t ocmd) = 0;
  virtual ~Transparent_msi() = default;
};


} }

