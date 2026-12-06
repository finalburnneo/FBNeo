// SH7709S cache / memory timing, ported from MAME (src/devices/cpu/sh/sh7709s.cpp, Jesus Ramos)
// license:BSD-3-Clause
//
// Every data access made by an instruction costs the stall cycles computed from a model of the
// 16KB 4-way operand/instruction cache, the SDRAM and the bus wait states. Instruction fetches
// are sampled at each data access. Values are hardcoded for the CV1000 board, as in MAME.
// Enabled with Sh3SetCacheTiming().

#define SH7709S_CACHE_SIZE			0x4000
#define SH7709S_CACHE_LINE_SIZE		16
#define SH7709S_CACHE_ENTRY_COUNT	(SH7709S_CACHE_SIZE / SH7709S_CACHE_LINE_SIZE)
#define SH7709S_CACHE_ASSOCIATIVITY	4
#define SH7709S_CACHE_BLOCKS		(SH7709S_CACHE_ENTRY_COUNT / SH7709S_CACHE_ASSOCIATIVITY)

#define SH3_BSC_MCR		((0xffffff68 - SH3_UPPER_REGBASE)/4)
#define SH3_CCN_CCR		((0xffffffec - SH3_UPPER_REGBASE)/4)

struct sh7709s_cache_entry
{
	UINT32 tag;		// address tag for entry
	UINT8 lru;		// LRU value [0, SH7709S_CACHE_ASSOCIATIVITY)
	UINT8 dirty;	// dirty bit for write eviction
};

static INT32 sh7709s_enabled = 0;

// most recently used entry of each set. Not saved: it is only a hint, checked against the entry
// before use.
static UINT8 m_set_mru[SH7709S_CACHE_BLOCKS];

static sh7709s_cache_entry m_cache[SH7709S_CACHE_BLOCKS][SH7709S_CACHE_ASSOCIATIVITY];
static UINT32 m_wb_address;
static UINT8 m_last_area_accessed;
static UINT8 m_last_area_accessed_was_write;
static UINT32 m_wb_active_cycles;
static UINT32 m_burst_continuation_remaining_cycles;
static UINT64 m_last_op_cycle_count;
static UINT8 m_cache_port_free;

static UINT32 sh7709s_access_addr;	// address of the last access below 0xe0000000 (MAME's arg0)
static UINT32 sh7709s_pc;			// address of the instruction being executed
static UINT64 sh7709s_cycle_base;	// sh3_total_cycles is reset every frame

#define SH7709S_PC(pc)		{ sh7709s_pc = (pc); }

static inline UINT64 sh7709s_total_cycles()
{
	return sh7709s_cycle_base + (INT64)sh3_total_cycles;
}

static inline UINT16 sh7709s_bcr2() { return m_sh3internal_upper[SH3_BSC_BCR12] & 0xffff; }
static inline UINT16 sh7709s_wcr1() { return m_sh3internal_upper[SH3_BSC_WCR12] >> 16; }
static inline UINT16 sh7709s_wcr2() { return m_sh3internal_upper[SH3_BSC_WCR12] & 0xffff; }
static inline UINT16 sh7709s_mcr()  { return m_sh3internal_upper[SH3_BSC_MCR] >> 16; }

static void sh7709s_reset()
{
	memset(m_cache, 0, sizeof(m_cache));
	m_wb_address = 0;
	m_last_area_accessed = 0;
	m_last_area_accessed_was_write = 0;
	m_wb_active_cycles = 0;
	m_burst_continuation_remaining_cycles = 0;
	m_last_op_cycle_count = 0;
	m_cache_port_free = 1;
	sh7709s_access_addr = 0;
	sh7709s_pc = 0;
	sh7709s_cycle_base = 0;
}

static void sh7709s_power_on_registers()
{
	// bcr2 = 0x3ff0, wcr1 = 0x3ff3, wcr2 = 0xffff, mcr = 0
	m_sh3internal_upper[SH3_BSC_BCR12] = (m_sh3internal_upper[SH3_BSC_BCR12] & 0xffff0000) | 0x3ff0;
	m_sh3internal_upper[SH3_BSC_WCR12] = (0x3ff3 << 16) | 0xffff;
	m_sh3internal_upper[SH3_BSC_MCR] &= 0x0000ffff;
}

static void sh7709s_scan()
{
	SCAN_VAR(m_cache);
	SCAN_VAR(m_wb_address);
	SCAN_VAR(m_last_area_accessed);
	SCAN_VAR(m_last_area_accessed_was_write);
	SCAN_VAR(m_wb_active_cycles);
	SCAN_VAR(m_burst_continuation_remaining_cycles);
	SCAN_VAR(m_last_op_cycle_count);
	SCAN_VAR(m_cache_port_free);
	SCAN_VAR(sh7709s_access_addr);
	SCAN_VAR(sh7709s_cycle_base);
}

// top 3 region bits allow for aliasing cached/uncached pointers to the same physical address
static inline INT32 sh7709s_is_cacheable(UINT32 address)
{
	UINT8 region = address >> 29;
	return region != 0x5 && region != 0x7;
}

static inline UINT32 sh7709s_get_area(UINT32 address)
{
	return (address & AM) >> 26;
}

// hardcoded for cv1k: area 3 is the SDRAM
static inline INT32 sh7709s_is_sdram_region(UINT32 address)
{
	return sh7709s_get_area(address) == 3;
}

// true on a hit; updates the cache state for the access
static INT32 sh7709s_cache_access(UINT32 address, INT32 write)
{
	if (!sh7709s_is_cacheable(address))
		return 0;

	address &= AM;

	UINT32 cache_address = address / SH7709S_CACHE_LINE_SIZE;
	UINT32 cache_block = cache_address % SH7709S_CACHE_BLOCKS;

	for (INT32 i = 0; i < SH7709S_CACHE_ASSOCIATIVITY; i++)
	{
		sh7709s_cache_entry *entry = &m_cache[cache_block][i];
		if (entry->tag == cache_address)
		{
			if (write)
				entry->dirty = 1;
			if (entry->lru != SH7709S_CACHE_ASSOCIATIVITY - 1)
			{
				for (INT32 j = 0; j < SH7709S_CACHE_ASSOCIATIVITY; j++)
				{
					sh7709s_cache_entry *update_entry = &m_cache[cache_block][j];
					if (update_entry->lru > entry->lru)
						update_entry->lru--;
				}
				entry->lru = SH7709S_CACHE_ASSOCIATIVITY - 1;
			}
			m_set_mru[cache_block] = i;
			return 1;
		}
	}

	// miss: evict the least recently used line
	for (INT32 i = 0; i < SH7709S_CACHE_ASSOCIATIVITY; i++)
	{
		sh7709s_cache_entry *entry = &m_cache[cache_block][i];
		if (entry->lru == 0)
		{
			if (entry->dirty)
				m_wb_address = entry->tag * SH7709S_CACHE_LINE_SIZE;
			entry->tag = cache_address;
			entry->lru = SH7709S_CACHE_ASSOCIATIVITY - 1;
			entry->dirty = write;
			for (INT32 j = 0; j < SH7709S_CACHE_ASSOCIATIVITY; j++)
			{
				sh7709s_cache_entry *update_entry = &m_cache[cache_block][j];
				if (i != j && update_entry->lru != 0)
					update_entry->lru--;
			}
			m_set_mru[cache_block] = i;
			break;
		}
	}

	return 0;
}

static UINT32 sh7709s_get_wcr1_timing(UINT32 area)
{
	if (area > 6 || area == 1)
		return 0;

	UINT32 area_val = (sh7709s_wcr1() >> (area * 2)) & 0x3;

	if (area_val == 0)
		return 1;

	return area_val;
}

static UINT32 sh7709s_get_wcr2_timing(UINT32 address)
{
	UINT32 area = sh7709s_get_area(address);
	UINT16 wcr2 = sh7709s_wcr2();

	if (area > 6 || area == 1)
		return 0;

	UINT32 area_val = 0;

	if (area == 0)
	{
		area_val = wcr2 & 0x7;
	}
	else if (area == 2 || area == 3)
	{
		wcr2 >>= 3;
		if (area == 3)
			wcr2 >>= 2;
		area_val = wcr2 & 0x3;
		if (area_val == 0)
			return 1;
		return area_val;
	}
	else
	{
		wcr2 >>= 7 + ((area - 4) * 3);
		area_val = wcr2 & 0x7;
	}

	static const UINT32 waits[8] = { 0, 1, 2, 3, 4, 6, 8, 10 };
	return waits[area_val];
}

static inline UINT32 sh7709s_mcr_tpc()  { return ((sh7709s_mcr() >> 14) & 0x3) + 1; }
static inline UINT32 sh7709s_mcr_rcd()  { return ((sh7709s_mcr() >> 12) & 0x3) + 1; }
static inline UINT32 sh7709s_mcr_trwl() { return ((sh7709s_mcr() >> 10) & 0x3) + 1; }

static UINT32 sh7709s_cache_line_fetch_count(UINT32 address)
{
	UINT32 area = sh7709s_get_area(address);

	// hardcoded for the 16-bit code rom of cv1k
	if (area == 0)
		return 8;

	if (area == 1)
		return 0;

	UINT32 bcr2_val = (sh7709s_bcr2() >> (area * 2)) & 0x3;

	return SH7709S_CACHE_LINE_SIZE >> (bcr2_val - 1);
}

static inline UINT64 sh7709s_remaining_cycles(UINT64 elapsed, UINT64 cycles)
{
	return (elapsed < cycles) ? (cycles - elapsed) : 0;
}

static inline UINT64 sh7709s_min64(UINT64 a, UINT64 b)
{
	return (a < b) ? a : b;
}

// cpu->bus cycle conversion hardcoded to 2x, the cv1k bus runs at 50MHz
// cache miss or uncached access: bus timing
static UINT32 sh7709s_miss_penalty(UINT32 address, INT32 write, UINT32 cpu_penalty)
{
	UINT64 elapsed_cycles = sh7709s_total_cycles() - m_last_op_cycle_count;
	UINT32 area = sh7709s_get_area(address);
	UINT32 bus_penalty = 0;
	cpu_penalty += sh7709s_is_cacheable(address) ? 1 : 0;

	if (sh7709s_is_sdram_region(address))
	{
		if (sh7709s_is_cacheable(address) || !write)
			bus_penalty += 1 + sh7709s_mcr_rcd() + sh7709s_get_wcr2_timing(address);
		else
			bus_penalty += 1 + sh7709s_mcr_rcd() + sh7709s_mcr_trwl();
	}
	else
	{
		if (sh7709s_is_cacheable(address))
			bus_penalty += (2 + sh7709s_get_wcr2_timing(address)) * sh7709s_cache_line_fetch_count(address);
		else
			bus_penalty += 2 + sh7709s_get_wcr2_timing(address);
	}

	// wcr1 idle cycles on area change (and uncached read -> write)
	if (area != m_last_area_accessed || (!m_last_area_accessed_was_write && !sh7709s_is_cacheable(address) && write))
	{
		UINT32 wcr1_idle_cycles = sh7709s_get_wcr1_timing(area) * 2;
		UINT64 wcr1_idle_cycles_left = sh7709s_remaining_cycles(elapsed_cycles, wcr1_idle_cycles);
		cpu_penalty += (UINT32)wcr1_idle_cycles_left;
		elapsed_cycles -= sh7709s_min64(elapsed_cycles, wcr1_idle_cycles);
	}

	m_last_area_accessed = area;
	m_last_area_accessed_was_write = (!sh7709s_is_cacheable(address) && write);

	// the rest of a previous burst still occupies the bus
	if (m_burst_continuation_remaining_cycles > 0)
	{
		UINT64 burst_cycles_left = sh7709s_remaining_cycles(elapsed_cycles, m_burst_continuation_remaining_cycles);
		cpu_penalty += (UINT32)burst_cycles_left;
		elapsed_cycles -= sh7709s_min64(elapsed_cycles, m_burst_continuation_remaining_cycles);
		m_burst_continuation_remaining_cycles = 0;
	}

	// a writeback eviction is still running
	if (m_wb_active_cycles > 0)
	{
		UINT64 wb_cycles_left = sh7709s_remaining_cycles(elapsed_cycles, m_wb_active_cycles);
		cpu_penalty += (UINT32)wb_cycles_left;
		elapsed_cycles -= sh7709s_min64(elapsed_cycles, m_wb_active_cycles);
		m_wb_active_cycles = 0;
	}

	// dirty line evicted: background cost paid by the next accesses
	if (m_wb_address != 0)
	{
		if (sh7709s_is_sdram_region(m_wb_address))
		{
			m_wb_active_cycles += sh7709s_mcr_tpc() * 2;
			m_wb_active_cycles += 3 * 2;
			m_burst_continuation_remaining_cycles = 0;
			m_wb_active_cycles += (1 + sh7709s_mcr_rcd() + 4 + sh7709s_mcr_trwl() + sh7709s_get_wcr1_timing(area) + sh7709s_mcr_tpc()) * 2;
		}
		else
		{
			m_wb_active_cycles += sh7709s_get_wcr1_timing(area) * 2;
			m_wb_active_cycles += ((2 + sh7709s_get_wcr2_timing(m_wb_address)) * sh7709s_cache_line_fetch_count(m_wb_address)) * 2;
		}

		m_wb_address = 0;
		m_last_area_accessed_was_write = 1;
	}
	else if (sh7709s_is_sdram_region(address) && sh7709s_is_cacheable(address))
		m_burst_continuation_remaining_cycles = (3 + sh7709s_mcr_tpc()) * 2;

	return cpu_penalty + (bus_penalty * 2);
}

static inline UINT32 sh7709s_access_penalty(UINT32 address, INT32 write)
{
	INT32 is_in_cache;
	const UINT32 cache_address = (address & AM) / SH7709S_CACHE_LINE_SIZE;
	const UINT32 cache_block = cache_address % SH7709S_CACHE_BLOCKS;
	sh7709s_cache_entry *e = &m_cache[cache_block][m_set_mru[cache_block]];

	// hit on the most recent line of its set: nothing changes but the dirty bit.
	// Tag 0 is excluded as flushed sets hold it in every way.
	if (e->tag == cache_address && e->lru == SH7709S_CACHE_ASSOCIATIVITY - 1 && cache_address != 0 && sh7709s_is_cacheable(address)) {
		if (write)
			e->dirty = 1;
		is_in_cache = 1;
	} else {
		is_in_cache = sh7709s_cache_access(address, write);
	}

	// cache port contention: an instruction fetch reads 2 instructions, so the port is free
	// every other access for data
	UINT32 cpu_penalty = 0;

	if (!m_cache_port_free)
		cpu_penalty++;

	m_cache_port_free = !m_cache_port_free;

	if (is_in_cache)
	{
		// background fill still running: drain it
		if (m_burst_continuation_remaining_cycles >= 6)
		{
			const UINT64 elapsed_cycles = sh7709s_total_cycles() - m_last_op_cycle_count;
			if (elapsed_cycles < 6)
			{
				UINT32 stall_fetch = m_burst_continuation_remaining_cycles - (UINT32)elapsed_cycles;
				m_burst_continuation_remaining_cycles -= 6;
				return stall_fetch + cpu_penalty;
			}
		}
		return cpu_penalty;
	}

	return sh7709s_miss_penalty(address, write, cpu_penalty);
}

static inline void sh7709s_update_access_cycles(UINT32 address, INT32 write)
{
	// cacheable instruction fetches are sampled at each data access
	if (sh7709s_is_cacheable(sh7709s_pc))
	{
		EAT(sh7709s_access_penalty(sh7709s_pc, 0));
		m_last_op_cycle_count = sh7709s_total_cycles();
	}

	EAT(sh7709s_access_penalty(address, write));
	m_last_op_cycle_count = sh7709s_total_cycles();
}

// data access made by an instruction (addresses from 0xe0000000 don't update the address, as in MAME)
#define SH7709S_ACCESS(write) { if (sh7709s_enabled) sh7709s_update_access_cycles(sh7709s_access_addr, write); }

// CCR write: CF (bit 3) invalidates the whole cache
static void sh7709s_ccr_w(UINT32 data)
{
	if (data & 0x8)
	{
		memset(m_cache, 0, sizeof(m_cache));

		// uncached instruction fetches of the flush loop (1024 iterations, 2 fetches each)
		if (sh7709s_enabled)
			EAT((2 * 2 * 1024) * (1 + sh7709s_mcr_rcd() + sh7709s_get_wcr2_timing(sh7709s_pc) + sh7709s_mcr_tpc()));
	}
}

// write to the memory mapped cache address array (0xf0000000 - 0xf0ffffff), data in its 32-bit lane
static void sh7709s_cache_address_array_w(UINT32 address, UINT32 data)
{
	UINT32 cache_entry_index = ((address - 0xf0000000) >> 2) / 4;

	// cv1k writes 0 to every entry to flush them
	if (!(data & 2))
	{
		UINT32 entry_block = cache_entry_index % SH7709S_CACHE_BLOCKS;
		UINT32 way = cache_entry_index / SH7709S_CACHE_BLOCKS;
		if (way >= SH7709S_CACHE_ASSOCIATIVITY) return;

		if (m_cache[entry_block][way].dirty)
		{
			UINT32 wb_address = m_cache[entry_block][way].tag * SH7709S_CACHE_LINE_SIZE;
			m_cache[entry_block][way].dirty = 0;
			// accesses to the address array are done from an uncached region
			EAT((2 + sh7709s_mcr_rcd() + 4 + sh7709s_mcr_trwl() + sh7709s_mcr_tpc() + sh7709s_get_wcr1_timing(3)) * 2);
			m_last_area_accessed = sh7709s_get_area(wb_address);
		}
	}
}

#define SH7709S_ARRAY_WRITE(A, lane) { if (sh7709s_enabled && ((A) & 0xff000000) == 0xf0000000) sh7709s_cache_address_array_w(A, lane); }

void Sh3SetCacheTiming(INT32 enable)
{
	sh7709s_enabled = enable;
}

void Sh3UpdateAccessCycles(UINT32 address, INT32 write)
{
	if (sh7709s_enabled) sh7709s_update_access_cycles(address, write);
}

INT32 Sh3GetCacheTiming()
{
	return sh7709s_enabled;
}

// bus cycles taken from the cpu by a device (blitter uploads)
void Sh3BusStall(INT32 cycles)
{
	if (sh7709s_enabled) EAT(cycles);
}
