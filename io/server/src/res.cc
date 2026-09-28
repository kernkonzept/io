/*
 * (c) 2010 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *          Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#include <l4/bid_config.h>
#include <l4/sys/capability>
#include <l4/sys/kip>
#include <l4/re/env>
#include <l4/re/error_helper>
#include <l4/re/util/cap_alloc>

#include <l4/cxx/avl_tree>
#include <l4/cxx/bitmap>
#include <l4/cxx/minmax>
#include <l4/sys/ipc.h>
#include <l4/sigma0/sigma0.h>

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

#include "debug.h"
#include "res.h"
#include "cfg.h"

enum
{
  Page_shift   = L4_PAGESHIFT,
  Min_rs_bits = 10,
  Min_rs_mul  = 1UL << Min_rs_bits,
  Min_rs      = Page_shift + Min_rs_bits,
};


struct Phys_region
{
  l4_addr_t phys;
  l4_addr_t size;

  bool operator < (Phys_region const &o) const noexcept
  { return phys + size - 1 < o.phys; }
  bool contains(Phys_region const &o) const noexcept
  { return o.phys >= phys && o.phys + o.size -1 <= phys + size -1; }
  bool overlaps(Phys_region const &o) const noexcept
  { return !(*this < o) && !(o < *this); }
  Phys_region() = default;
  Phys_region(l4_addr_t phys, l4_addr_t size) : phys(phys), size(size) {}
};

struct Io_region : public Phys_region, public cxx::Avl_tree_node
{
  l4_addr_t virt;

  mutable cxx::Bitmap_base pages;
  cxx::Bitmap_base cached;

  /*
   * Regions can be replaced by bigger regions. They lie completely within that
   * region because everything is log2 aligned and sized. Their areas stay
   * mapped because callers of res_map_iomem() may still use addresses in them.
   * Clients may have obtained mappings from them as well, so they are needed
   * to revoke these mappings.
   *
   * The superseded regions form a tree structure. The `superseded` pointer
   * points to a list head of regions that were replaced by this region.
   * Because multiple regions can be replaced, they form a single linked list
   * through `next_superseded`. Those replaced regions could have replaced
   * other regions before.
   *
   *     +------------------------------------------------------+
   *     |                                                      |
   *     +------------------------------------------------------+
   *       |
   *     [superseded]
   *       V
   *     +---+                    +-----------------------------+
   *     |   |-[next_superseded]->|                             |
   *     +---+                    +-----------------------------+
   *                                |
   *                              [superseded]
   *                                V
   *                              +---+                     +---+
   *                              |   | -[next_superseded]->|   |
   *                              +---+                     +---+
   */

  /// First region that was superseded by this region.
  Io_region *superseded = nullptr;
  /// Next region that was replaced by the same region.
  Io_region *next_superseded = nullptr;

  Io_region() : virt(0), pages(nullptr), cached(nullptr) {}
  Io_region(Phys_region const &pr)
  : Phys_region(pr), virt(0), pages(nullptr), cached(nullptr)
  {}

  Io_region(Io_region const &) = delete;
  Io_region &operator = (Io_region const &) = delete;

  ~Io_region()
  {
    free(pages.bit_buffer());
    free(cached.bit_buffer());
  }
};

struct Io_region_get_key
{
  typedef Phys_region Key_type;
  static Phys_region const &key_of(Io_region const *o) { return *o; }

};

typedef cxx::Avl_tree<Io_region, Io_region_get_key> Io_set;

static Io_set io_set;

static L4::Cap<void> sigma0;

int res_init()
{
  sigma0 = L4Re::chkcap(L4Re::Env::env()->get_cap<void>("sigma0"),
                        "getting sigma0 cap", 0);

#if 0
  L4::Kip::Mem_desc *md = L4::Kip::Mem_desc::first(l4re_kip());
  L4::Kip::Mem_desc *mde = md + L4::Kip::Mem_desc::count(l4re_kip());
  for (; md < mde; ++md)
    {
      if (md->type() == L4::Kip::Mem_desc::Arch)
	{
	  printf("ARCH REGION %014lx-%014lx (%02x:%02x)\n",
	         md->start(), md->end(), md->type(), md->sub_type());
	  res_map_iomem(md->start(), md->size());
	}
    }
#endif
  return 0;
};

/**
 * Map physical memory range from sigma0 to the current task.
 *
 * \param phys  Physical address to map from.
 * \param virt  Virtual address to map to.
 * \param size  Size of the area to map.
 *
 * \pre `phys`, `virt`, and `size` are aligned to a power of two.
 *
 * \retval 0           Requested range mapped successfully.
 * \retval -L4_ERANGE  Input values are not page aligned.
 * \retval <0          Error during sigma0 request.
 */
static long
map_iomem_range(l4_addr_t phys, l4_addr_t virt, l4_addr_t size, bool cached)
{
  unsigned p2sz = L4_PAGESHIFT;
  long res;

  if ((phys & ~(~0UL << p2sz)) || (virt & ~(~0UL << p2sz))
      || (size & ~(~0UL << p2sz)))
    return -L4_ERANGE;

  while (size)
    {
      // Search for the largest power of two page size that fits
      // the requested region to map at once.
      while (p2sz < 22)
	{
	  unsigned n = p2sz + 1;
	  if ((phys & ~(~0UL << n)) || ((1UL << n) > size))
	    break;
	  ++p2sz;
	}

      l4_msg_regs_t *m = l4_utcb_mr_u(l4_utcb());
      l4_buf_regs_t *b = l4_utcb_br_u(l4_utcb());
      l4_msgtag_t tag = l4_msgtag(L4_PROTO_SIGMA0, 2, 0, 0);
      m->mr[0] = cached ? SIGMA0_REQ_FPAGE_IOMEM_CACHED
                        : SIGMA0_REQ_FPAGE_IOMEM;
      m->mr[1] = l4_fpage(phys, p2sz, L4_FPAGE_RWX).raw;

      b->bdr   = 0;
      b->br[0] = L4_ITEM_MAP;
      b->br[1] = l4_fpage(virt, p2sz, L4_FPAGE_RWX).raw;
      tag = l4_ipc_call(sigma0.cap(), l4_utcb(), tag, L4_IPC_NEVER);

      res = l4_error(tag);
      if (res < 0)
	return res;

      phys += 1UL << p2sz;
      virt += 1UL << p2sz;
      size -= 1UL << p2sz;

      if (!size)
	break;

      while ((1UL << p2sz) > size)
	--p2sz;
    }
  return 0;
}

/**
 * Request mapping of physical MMIO to our address space from Sigma0.
 *
 * Chose an I/O region 'iomem' which is log2-sized, log2-aligned and which
 * contains the entire region from phys..phys+size-1. Map this I/O region from
 * Sigma0 and remember that this physical region is mapped into our address
 * space (in the 'io_set' AVL tree).
 */
l4_addr_t res_map_iomem(l4_uint64_t phys, l4_uint64_t size, bool cached)
{
  if (   size > std::numeric_limits<l4_umword_t>::max()
      || phys > std::numeric_limits<l4_umword_t>::max() - size)
    {
      // This can happen on 32-bit systems where Phys_region can only handle
      // addresses up to 4GB.
      d_printf(DBG_WARN,
               "MMIO region 0x%llx/0x%llx not addressable!\n", phys, size);
      return 0;
    }

  int p2size = Min_rs;
  while ((1UL << p2size) < (size + (phys - l4_trunc_size(phys, p2size))))
    ++p2size;

  Phys_region r;
  r.phys = l4_trunc_page(phys);
  r.size = l4_round_page(size + phys - r.phys);

  // The regions are disjoint. So a region that contains `r` is the only one
  // that overlaps `r`.
  Io_region *iomem = io_set.find_node(r);
  if (!iomem || !iomem->contains(r))
    {
      // we need to look for proper aligned and sized regions here
      Phys_region io_reg(l4_trunc_size(phys, p2size), 1UL << p2size);

      auto region = std::make_unique<Io_region>(io_reg);

      // start searching for virtual region at L4_PAGESIZE
#ifdef CONFIG_MMU
      region->virt = L4_PAGESIZE;
      int res = L4Re::Env::env()->rm()->reserve_area(&region->virt,
          region->size, L4Re::Rm::F::Search_addr, p2size);
#else
      region->virt = region->phys;
      int res = L4Re::Env::env()->rm()->reserve_area(&region->virt,
          region->size, L4Re::Rm::Flags(0), p2size);
#endif

      if (res < 0)
        return 0;

      l4_size_t bytes
        = cxx::Bitmap_base::bit_buffer_bytes(region->size >> Page_shift);
      region->pages = cxx::Bitmap_base(malloc(bytes));
      region->cached = cxx::Bitmap_base(malloc(bytes));
      if (!region->pages.bit_buffer() || !region->cached.bit_buffer())
        {
          L4Re::Env::env()->rm()->free_area(region->virt);
          return 0;
        }

      memset(region->pages.bit_buffer(), 0, bytes);
      memset(region->cached.bit_buffer(), 0, bytes);

      // All regions are log2-sized and log2-aligned. None of them contains
      // `r`, so the regions that overlap `io_reg` lie within it.
      while (Io_region *reg = io_set.find_node(io_reg))
        {
          io_set.remove(*reg);
          reg->next_superseded = region->superseded;
          region->superseded = reg;
        }

      // the set owns the region from now on
      iomem = region.release();
      io_set.insert(iomem);

      d_printf(DBG_DEBUG, "new iomem region: p=%014lx v=%014lx s=%lx (bmb=%p)\n",
               iomem->phys, iomem->virt, iomem->size,
               iomem->pages.bit_buffer());
    }

  l4_addr_t min = 0, max;
  bool need_map = false;
  int all_ok = 0;

  // The loop goes one page beyond the requested mapping length. Note that this
  // page may be outside of the iomem region, so its bits in the page bitmaps
  // must not be accessed.
  l4_addr_t const end_page = (r.size + r.phys - iomem->phys) >> Page_shift;
  for (l4_addr_t i = (r.phys - iomem->phys) >> Page_shift; i <= end_page; ++i)
    {
      // Install required mappings as soon as we are either
      //   a) at the end of loop, or
      //   b) if a page is already mapped and we don't need to upgrade the
      //      mapping.
      if (need_map && (i == end_page
	               || (iomem->pages[i] && (!cached || iomem->cached[i]))))
	{
	  max = i << Page_shift;
	  need_map = false;

	  int res = map_iomem_range(iomem->phys + min, iomem->virt + min,
	                            max - min, cached);

	  d_printf(DBG_DEBUG2, "map mem: p=%014lx v=%014lx s=%lx %s: %s(%d)\n",
	           iomem->phys + min,
                   iomem->virt + min, max - min,
                   cached ? "cached" : "uncached",
                   res < 0 ? "failed" : "done", res);

	  if (res >= 0)
	    {
	      for (l4_addr_t x = min >> Page_shift; x < i; ++x)
	        {
		  iomem->pages.set_bit(x);
		  iomem->cached.bit(x, cached);
		}
	    }
	  else
	    all_ok = res;
	}
      else if (need_map)
        continue;
      // A new mapping region is started by either
      //   a) the first unmapped page in the range, or
      //   b) the first page that needs to be upgraded to a cached mapping.
      else if (i < end_page
               && (!iomem->pages[i] || (cached && !iomem->cached[i])))
	{
	  min = i << Page_shift;
	  need_map = true;
	}
    }

  if (all_ok < 0)
    return 0;

  return iomem->virt + phys - iomem->phys;
}

/**
 * Unmap the memory region [start, last] from all spaces that got it mapped
 * from io. The mapping of io itself stays intact.
 */
void res_unmap_from_clients(l4_addr_t start, l4_addr_t last)
{
  auto task = L4Re::Env::env()->task();
  for (;;)
    {
      // `last + 1` wraps to 0 if the region ends at the top of the address
      // space. l4_fpage_max_order() copes with that because it compares
      // against `max_addr - 1`.
      unsigned char order = l4_fpage_max_order(L4_PAGESHIFT, start,
                                               start, last + 1, start);
      task->unmap(l4_fpage(start, order, L4_FPAGE_RWX), L4_FP_OTHER_SPACES);
      l4_addr_t size = 1UL << order;
      if (last - start < size)
        break;
      start += size;
    }
}

/**
 * Revoke the client mappings of the part of `r` that lies within `reg` and
 * within the regions superseded by `reg`.
 *
 * \pre `reg` overlaps `r`.
 */
static void revoke_iomem(Io_region const *reg, Phys_region const &r)
{
  l4_addr_t first = cxx::max(reg->phys, r.phys);
  l4_addr_t last = cxx::min(reg->phys + reg->size - 1, r.phys + r.size - 1);
  res_unmap_from_clients(reg->virt + (first - reg->phys),
                         reg->virt + (last - reg->phys));

  // Superseded regions lie within `reg`, so only overlapping ones matter.
  for (Io_region const *s = reg->superseded; s; s = s->next_superseded)
    if (s->overlaps(r))
      revoke_iomem(s, r);
}

/**
 * Revoke the mappings of physical MMIO that other spaces obtained from io.
 *
 * All mappings of the given physical region are revoked, regardless of how
 * they were obtained through res_map_iomem(). The mappings of io itself stay
 * intact.
 */
void res_revoke_iomem(l4_uint64_t phys, l4_uint64_t size)
{
  // res_map_iomem() cannot have mapped such a region.
  if (   !size
      || size > std::numeric_limits<l4_umword_t>::max()
      || phys > std::numeric_limits<l4_umword_t>::max() - size)
    return;

  Phys_region r;
  r.phys = l4_trunc_page(phys);
  r.size = l4_round_page(size + phys - r.phys);

  l4_addr_t const last = r.phys + r.size - 1;
  l4_addr_t addr = r.phys;
  for (;;)
    {
      // The regions in `io_set` are disjoint: this finds the region that
      // contains `addr` or else the next one above it.
      Io_region const *reg = io_set.lower_bound_node(Phys_region(addr, 1));
      if (!reg || reg->phys > last)
        break;

      revoke_iomem(reg, r);

      if (reg->phys + reg->size - 1 >= last)
        break;
      addr = reg->phys + reg->size;
    }
}

#if defined(__x86_64__) || defined(__i386__)

#include <l4/util/port_io.h>
#include <l4/util/splitlog2.h>

enum
{
  Log2_num_ioports = 16,
  Num_ioports = 1U << Log2_num_ioports
};

static l4_umword_t iobitmap[Num_ioports / L4_MWORD_BITS];

static l4_umword_t get_iobit(unsigned port)
{
  return iobitmap[port / L4_MWORD_BITS] & (1UL << (port % L4_MWORD_BITS));
}

static void set_iobit(unsigned port)
{
  iobitmap[port / L4_MWORD_BITS] |= (1UL << (port % L4_MWORD_BITS));
}

static long map_ioport_chunk(l4_addr_t start, l4_addr_t, int log2size)
{
  int ret = l4util_ioport_map(sigma0.cap(), start, log2size);
  if (ret == 0)
    {
      unsigned nr_ports = 1U << log2size;
      for (unsigned i = 0; i < nr_ports; ++i)
        set_iobit(start + i);
    }

  return ret;
}

int res_get_ioport(unsigned port, int order)
{
  if (order < 0 || order > Log2_num_ioports || port >= Num_ioports)
    return -L4_EINVAL;

  unsigned nr_ports = 1U << order;
  if (port + nr_ports > Num_ioports)
    return -L4_EINVAL;

  bool map = false;
  for (unsigned i = 0; i < nr_ports; ++i)
    if (!get_iobit(port + i))
      {
	map = true;
	break;
      }

  if (!map)
    return 0;

  return l4util_splitlog2_hdl(port, port + nr_ports - 1, map_ioport_chunk);
}

/**
 * Unmap the I/O ports from all spaces that got them mapped from io.
 *
 * The I/O ports of io itself stay intact.
 *
 * \param port  The first port to revoke
 * \param size  Number of ports
 */
void res_revoke_ioport(unsigned port, unsigned size)
{
  if (size == 0 || port >= Num_ioports)
    return;

  l4_addr_t start = port;
  l4_addr_t last = port + cxx::min(Num_ioports - port, size) - 1;
  auto task = L4Re::Env::env()->task();
  for (;;)
    {
      unsigned char order = l4_fpage_max_order(0, start, start, last + 1,
                                               start);
      task->unmap(l4_iofpage(start, order), L4_FP_OTHER_SPACES);
      l4_addr_t unmap_size = 1UL << order;
      if (last - start < unmap_size)
        break;
      start += unmap_size;
    }
}

#endif
