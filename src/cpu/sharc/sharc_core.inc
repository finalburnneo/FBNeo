// ---- sharcdma.hxx ----
// license:BSD-3-Clause
// copyright-holders:Ville Linde
/* SHARC DMA operations */

#define DMA_PMODE_NO_PACKING        0
#define DMA_PMODE_16_32             1
#define DMA_PMODE_16_48             2
#define DMA_PMODE_32_48             3
#define DMA_PMODE_8_48              4

static void schedule_chained_dma_op(int channel, UINT32 dma_chain_ptr, int chained_direction)
{
	UINT32 op_ptr = 0x20000 + (dma_chain_ptr & 0x1ffff);

	UINT32 int_index        = dm_read32(op_ptr - 0);
	UINT32 int_modifier     = dm_read32(op_ptr - 1);
	UINT32 int_count        = dm_read32(op_ptr - 2);
	UINT32 chain_ptr        = dm_read32(op_ptr - 3);
	//UINT32 gen_purpose        = dm_read32(op_ptr - 4);
	UINT32 ext_index        = dm_read32(op_ptr - 5);
	UINT32 ext_modifier     = dm_read32(op_ptr - 6);
	UINT32 ext_count        = dm_read32(op_ptr - 7);

	if (m_core->dma_op[channel].active)
	{
		sharc_fatal("schedule_chained_dma_op: DMA operation already scheduled at %08X!\n", m_core->pc);
	}

	if (chained_direction)      // Transmit to external
	{
		m_core->dma_op[channel].dst           = ext_index;
		m_core->dma_op[channel].dst_modifier  = ext_modifier;
		m_core->dma_op[channel].dst_count     = ext_count;
		m_core->dma_op[channel].src           = int_index;
		m_core->dma_op[channel].src_modifier  = int_modifier;
		m_core->dma_op[channel].src_count     = int_count;
	}
	else                        // Receive from external
	{
		m_core->dma_op[channel].src           = ext_index;
		m_core->dma_op[channel].src_modifier  = ext_modifier;
		m_core->dma_op[channel].src_count     = ext_count;
		m_core->dma_op[channel].dst           = int_index;
		m_core->dma_op[channel].dst_modifier  = int_modifier;
		m_core->dma_op[channel].dst_count     = int_count;
	}

	m_core->dma_op[channel].pmode = 0;
	m_core->dma_op[channel].chain_ptr = chain_ptr;
	m_core->dma_op[channel].chained_direction = chained_direction;

	m_core->dma_op[channel].chained = true;
	m_core->dma_op[channel].active = true;


	// enable busy flag
	m_core->dma_status |= (1 << channel);
}

static void schedule_dma_op(int channel, UINT32 src, UINT32 dst, int src_modifier, int dst_modifier, int src_count, int dst_count, int pmode)
{
	if (m_core->dma_op[channel].active)
	{
		sharc_fatal("schedule_dma_op: DMA operation already scheduled at %08X!\n", m_core->pc);
	}

	m_core->dma_op[channel].src = src;
	m_core->dma_op[channel].dst = dst;
	m_core->dma_op[channel].src_modifier = src_modifier;
	m_core->dma_op[channel].dst_modifier = dst_modifier;
	m_core->dma_op[channel].src_count = src_count;
	m_core->dma_op[channel].dst_count = dst_count;
	m_core->dma_op[channel].pmode = pmode;
	m_core->dma_op[channel].chain_ptr = 0;

	m_core->dma_op[channel].chained = false;
	m_core->dma_op[channel].active = true;


	// enable busy flag
	m_core->dma_status |= (1 << channel);
}

static void dma_run_cycle(int channel)
{
	if (m_core->dma_status & (1 << channel))
	{
		UINT32 src = m_core->dma_op[channel].src;
		UINT32 dst = m_core->dma_op[channel].dst;
		int src_modifier = m_core->dma_op[channel].src_modifier;
		int dst_modifier = m_core->dma_op[channel].dst_modifier;
		int src_count = m_core->dma_op[channel].src_count;
		//int dst_count     = m_core->dma_op[channel].dst_count;
		int pmode = m_core->dma_op[channel].pmode;

		switch (pmode)
		{
			case DMA_PMODE_NO_PACKING:
			{
				UINT32 data = dm_read32(src);
				dm_write32(dst, data);
				src += src_modifier;
				dst += dst_modifier;
				src_count--;
				break;
			}
			case DMA_PMODE_16_32:
			{
				UINT32 data = ((dm_read32(src + 0) & 0xffff) << 16) | (dm_read32(src + 1) & 0xffff);

				dm_write32(dst, data);
				src += src_modifier * 2;
				dst += dst_modifier;
				src_count -= 2;
				break;
			}
			case DMA_PMODE_8_48:
			{
				UINT64 data = ((UINT64)(dm_read32(src + 0) & 0xff) << 0) |
					((UINT64)(dm_read32(src + 1) & 0xff) << 8) |
					((UINT64)(dm_read32(src + 2) & 0xff) << 16) |
					((UINT64)(dm_read32(src + 3) & 0xff) << 24) |
					((UINT64)(dm_read32(src + 4) & 0xff) << 32) |
					((UINT64)(dm_read32(src + 5) & 0xff) << 40);

				pm_write48(dst, data);
				src += src_modifier * 6;
				dst += dst_modifier;
				src_count -= 6;
				break;
			}
			default:
			{
				sharc_fatal("SHARC: dma_op: unimplemented packing mode %d\n", pmode);
			}
		}

		m_core->dma_op[channel].src_count = src_count;
		m_core->dma_op[channel].src = src;
		m_core->dma_op[channel].dst = dst;

		if (src_count <= 0)
		{
			// clear busy flag
			m_core->dma_status &= ~(1 << channel);

			m_core->dma_op[channel].active = false;

			// raise interrupt if
			//  * non-chained DMA
			//  * chained-DMA with PCI set in the next chain pointer
			if (!m_core->dma_op[channel].chained || (m_core->dma_op[channel].chained && (m_core->dma_op[channel].chain_ptr & 0x20000)))
			{
				m_core->irptl |= (1 << (channel + 10));

				// DMA interrupt
				if (m_core->imask & (1 << (channel + 10)))
				{
					m_core->irq_pending |= 1 << (channel + 10);
				}
			}

			// schedule chained op if chaining
			if ((m_core->dma_op[channel].chain_ptr & 0x1ffff) != 0)
			{
				schedule_chained_dma_op(channel, m_core->dma_op[channel].chain_ptr, m_core->dma_op[channel].chained_direction);
			}
		}
	}
}

static void sharc_dma_exec(int channel)
{
	UINT32 src, dst;
	UINT32 src_count, dst_count;
	UINT32 src_modifier, dst_modifier;
	int chen, tran, dtype, pmode, /*mswf, master,*/ ishake, intio/*, ext, flsh*/;

	chen = (m_core->dma[channel].control >> 1) & 0x1;
	tran = (m_core->dma[channel].control >> 2) & 0x1;
	dtype = (m_core->dma[channel].control >> 5) & 0x1;
	pmode = (m_core->dma[channel].control >> 6) & 0x3;
	//mswf = (m_core->dma[channel].control >> 8) & 0x1;
	//master = (m_core->dma[channel].control >> 9) & 0x1;
	ishake = (m_core->dma[channel].control >> 10) & 0x1;
	intio = (m_core->dma[channel].control >> 11) & 0x1;
	//ext = (m_core->dma[channel].control >> 12) & 0x1;
	//flsh = (m_core->dma[channel].control >> 13) & 0x1;

	if (ishake)
		sharc_fatal("SHARC: dma_exec: handshake not supported\n");
	if (intio)
		sharc_fatal("SHARC: dma_exec: single-word interrupt enable not supported\n");


	if (chen)       // Chained DMA
	{
		UINT32 dma_chain_ptr = m_core->dma[channel].chain_ptr & 0x1ffff;

		schedule_chained_dma_op(channel, dma_chain_ptr, tran);
	}
	else
	{
		if (tran)       // Transmit to external
		{
			dst = m_core->dma[channel].ext_index;
			dst_modifier = m_core->dma[channel].ext_modifier;
			dst_count = m_core->dma[channel].ext_count;
			src = (m_core->dma[channel].int_index & 0x1ffff) | 0x20000;
			src_modifier = m_core->dma[channel].int_modifier;
			src_count = m_core->dma[channel].int_count;
		}
		else            // Receive from external
		{
			src = m_core->dma[channel].ext_index;
			src_modifier = m_core->dma[channel].ext_modifier;
			src_count = m_core->dma[channel].ext_count;
			dst = (m_core->dma[channel].int_index & 0x1ffff) | 0x20000;
			dst_modifier = m_core->dma[channel].int_modifier;
			dst_count = m_core->dma[channel].int_count;
		}

		if (dtype)
			//if (src_count != dst_count)
		{
			pmode = DMA_PMODE_8_48;
		}

		schedule_dma_op(channel, src, dst, src_modifier, dst_modifier, src_count, dst_count, pmode);
	}
}


// ---- sharcops.hxx ----
// license:BSD-3-Clause
// copyright-holders:Ville Linde
#define PM_REG_I(x)         (m_core->dag2.i[x])
#define PM_REG_M(x)         (m_core->dag2.m[x])
#define PM_REG_B(x)         (m_core->dag2.b[x])
#define PM_REG_L(x)         (m_core->dag2.l[x])
#define DM_REG_I(x)         (m_core->dag1.i[x])
#define DM_REG_M(x)         (m_core->dag1.m[x])
#define DM_REG_B(x)         (m_core->dag1.b[x])
#define DM_REG_L(x)         (m_core->dag1.l[x])

#define REG_PC              0x63
#define REG_PCSTK           0x64
#define REG_PCSTKP          0x65
#define REG_LADDR           0x66
#define REG_CURLCNTR        0x67
#define REG_LCNTR           0x68
#define REG_USTAT1          0x70
#define REG_USTAT2          0x71
#define REG_IRPTL           0x79
#define REG_MODE2           0x7a
#define REG_MODE1           0x7b
#define REG_ASTAT           0x7c
#define REG_IMASK           0x7d
#define REG_STKY            0x7e
#define REG_IMASKP          0x7f



#define REG(x)      (m_core->r[x].r)
#define UIREG(x)    UINT32(m_core->r[x].r)
#define FREG(x)     (m_core->r[x].f)

// The ADSP-2106x circular buffer occupies [B, B+L), so a post-modified index that reaches B+L wraps.
#define UPDATE_CIRCULAR_BUFFER_PM(x)                        \
	{                                                       \
		if (PM_REG_L(x) != 0)                               \
		{                                                   \
			if (PM_REG_I(x) >= PM_REG_B(x)+PM_REG_L(x))     \
			{                                               \
				PM_REG_I(x) -= PM_REG_L(x);                 \
			}                                               \
			else if (PM_REG_I(x) < PM_REG_B(x))             \
			{                                               \
				PM_REG_I(x) += PM_REG_L(x);                 \
			}                                               \
		}                                                   \
	}

#define UPDATE_CIRCULAR_BUFFER_DM(x)                        \
	{                                                       \
		if (DM_REG_L(x) != 0)                               \
		{                                                   \
			if (DM_REG_I(x) >= DM_REG_B(x)+DM_REG_L(x))     \
			{                                               \
				DM_REG_I(x) -= DM_REG_L(x);                 \
			}                                               \
			else if (DM_REG_I(x) < DM_REG_B(x))             \
			{                                               \
				DM_REG_I(x) += DM_REG_L(x);                 \
			}                                               \
		}                                                   \
	}

#define SHARC_COND_LT  ((m_core->astat & AF) ? ((m_core->astat & AN) && !(m_core->astat & AZ)) : (bool(m_core->astat & AN) != ((m_core->astat & AV) && !(m_core->mode1 & MODE1_ALUSAT))))
#define SHARC_COND_LE  ((m_core->astat & AZ) || ((m_core->astat & AF) ? (m_core->astat & AN) : (bool(m_core->astat & AN) != ((m_core->astat & AV) && !(m_core->mode1 & MODE1_ALUSAT)))))

/*****************************************************************************/

static void add_systemreg_write_latency_effect(int sysreg, UINT32 data, UINT32 prev_data)
{
	if (m_core->systemreg_latency_cycles > 0)
	{
		//sharc_fatal("add_systemreg_write_latency_effect: already scheduled! (reg: %02X, data: %08X, PC: %08X)", systemreg_latency_reg, systemreg_latency_data, m_core->pc);
		systemreg_write_latency_effect();
	}

	m_core->systemreg_latency_cycles = 2;
	m_core->systemreg_latency_reg = sysreg;
	m_core->systemreg_latency_data = data;
	m_core->systemreg_previous_data = prev_data;
}

static void systemreg_write_latency_effect()
{
	UINT32 const data = m_core->systemreg_latency_data;
	UINT32 const old_data = m_core->systemreg_previous_data;

	switch (m_core->systemreg_latency_reg)
	{
		case 0xb:   /* MODE1 */
		{
			UINT32 const diff = data ^ old_data;
			m_core->mode1 = data;

			if (diff & MODE1_BR8)
			{
				sharc_fatal("systemreg_latency_op: enable I8 bit-reversing");
			}
			if (diff & MODE1_BR0)
			{
				sharc_fatal("systemreg_latency_op: enable I0 bit-reversing");
			}
			if (diff & MODE1_SRCU)
			{
				sharc_fatal("systemreg_latency_op: enable MR alternate");
			}

			if (diff & MODE1_SRD1H) // Switch DAG1 7-4
			{

				std::swap(m_core->dag1.i[4], m_core->dag1_alt.i[4]);
				std::swap(m_core->dag1.i[5], m_core->dag1_alt.i[5]);
				std::swap(m_core->dag1.i[6], m_core->dag1_alt.i[6]);
				std::swap(m_core->dag1.i[7], m_core->dag1_alt.i[7]);
				std::swap(m_core->dag1.m[4], m_core->dag1_alt.m[4]);
				std::swap(m_core->dag1.m[5], m_core->dag1_alt.m[5]);
				std::swap(m_core->dag1.m[6], m_core->dag1_alt.m[6]);
				std::swap(m_core->dag1.m[7], m_core->dag1_alt.m[7]);
				std::swap(m_core->dag1.l[4], m_core->dag1_alt.l[4]);
				std::swap(m_core->dag1.l[5], m_core->dag1_alt.l[5]);
				std::swap(m_core->dag1.l[6], m_core->dag1_alt.l[6]);
				std::swap(m_core->dag1.l[7], m_core->dag1_alt.l[7]);
				std::swap(m_core->dag1.b[4], m_core->dag1_alt.b[4]);
				std::swap(m_core->dag1.b[5], m_core->dag1_alt.b[5]);
				std::swap(m_core->dag1.b[6], m_core->dag1_alt.b[6]);
				std::swap(m_core->dag1.b[7], m_core->dag1_alt.b[7]);
			}
			if (diff & MODE1_SRD1L) // Switch DAG1 3-0
			{

				std::swap(m_core->dag1.i[0], m_core->dag1_alt.i[0]);
				std::swap(m_core->dag1.i[1], m_core->dag1_alt.i[1]);
				std::swap(m_core->dag1.i[2], m_core->dag1_alt.i[2]);
				std::swap(m_core->dag1.i[3], m_core->dag1_alt.i[3]);
				std::swap(m_core->dag1.m[0], m_core->dag1_alt.m[0]);
				std::swap(m_core->dag1.m[1], m_core->dag1_alt.m[1]);
				std::swap(m_core->dag1.m[2], m_core->dag1_alt.m[2]);
				std::swap(m_core->dag1.m[3], m_core->dag1_alt.m[3]);
				std::swap(m_core->dag1.l[0], m_core->dag1_alt.l[0]);
				std::swap(m_core->dag1.l[1], m_core->dag1_alt.l[1]);
				std::swap(m_core->dag1.l[2], m_core->dag1_alt.l[2]);
				std::swap(m_core->dag1.l[3], m_core->dag1_alt.l[3]);
				std::swap(m_core->dag1.b[0], m_core->dag1_alt.b[0]);
				std::swap(m_core->dag1.b[1], m_core->dag1_alt.b[1]);
				std::swap(m_core->dag1.b[2], m_core->dag1_alt.b[2]);
				std::swap(m_core->dag1.b[3], m_core->dag1_alt.b[3]);
			}
			if (diff & MODE1_SRD2H) // Switch DAG2 15-12
			{

				std::swap(m_core->dag2.i[4], m_core->dag2_alt.i[4]);
				std::swap(m_core->dag2.i[5], m_core->dag2_alt.i[5]);
				std::swap(m_core->dag2.i[6], m_core->dag2_alt.i[6]);
				std::swap(m_core->dag2.i[7], m_core->dag2_alt.i[7]);
				std::swap(m_core->dag2.m[4], m_core->dag2_alt.m[4]);
				std::swap(m_core->dag2.m[5], m_core->dag2_alt.m[5]);
				std::swap(m_core->dag2.m[6], m_core->dag2_alt.m[6]);
				std::swap(m_core->dag2.m[7], m_core->dag2_alt.m[7]);
				std::swap(m_core->dag2.l[4], m_core->dag2_alt.l[4]);
				std::swap(m_core->dag2.l[5], m_core->dag2_alt.l[5]);
				std::swap(m_core->dag2.l[6], m_core->dag2_alt.l[6]);
				std::swap(m_core->dag2.l[7], m_core->dag2_alt.l[7]);
				std::swap(m_core->dag2.b[4], m_core->dag2_alt.b[4]);
				std::swap(m_core->dag2.b[5], m_core->dag2_alt.b[5]);
				std::swap(m_core->dag2.b[6], m_core->dag2_alt.b[6]);
				std::swap(m_core->dag2.b[7], m_core->dag2_alt.b[7]);
			}
			if (diff & MODE1_SRD2L) // Switch DAG2 11-8
			{

				std::swap(m_core->dag2.i[0], m_core->dag2_alt.i[0]);
				std::swap(m_core->dag2.i[1], m_core->dag2_alt.i[1]);
				std::swap(m_core->dag2.i[2], m_core->dag2_alt.i[2]);
				std::swap(m_core->dag2.i[3], m_core->dag2_alt.i[3]);
				std::swap(m_core->dag2.m[0], m_core->dag2_alt.m[0]);
				std::swap(m_core->dag2.m[1], m_core->dag2_alt.m[1]);
				std::swap(m_core->dag2.m[2], m_core->dag2_alt.m[2]);
				std::swap(m_core->dag2.m[3], m_core->dag2_alt.m[3]);
				std::swap(m_core->dag2.l[0], m_core->dag2_alt.l[0]);
				std::swap(m_core->dag2.l[1], m_core->dag2_alt.l[1]);
				std::swap(m_core->dag2.l[2], m_core->dag2_alt.l[2]);
				std::swap(m_core->dag2.l[3], m_core->dag2_alt.l[3]);
				std::swap(m_core->dag2.b[0], m_core->dag2_alt.b[0]);
				std::swap(m_core->dag2.b[1], m_core->dag2_alt.b[1]);
				std::swap(m_core->dag2.b[2], m_core->dag2_alt.b[2]);
				std::swap(m_core->dag2.b[3], m_core->dag2_alt.b[3]);
			}
			if (diff & MODE1_SRRFH)
			{

				for (int i = 8; i < 16; i++)
					std::swap(m_core->r[i].r, m_core->reg_alt[i].r);
			}
			if (diff & MODE1_SRRFL)
			{

				for (int i = 0; i < 8; i++)
					std::swap(m_core->r[i].r, m_core->reg_alt[i].r);
			}
			if (diff & MODE1_SSE)   // Short word sign extension
			{
				if (data & MODE1_SSE)
					m_dm_short_se = 1;
				else
					m_dm_short_se = 0;
			}
			break;
		}
		default:    sharc_fatal("systemreg_latency_op: unknown register %02X at %08X\n", m_core->systemreg_latency_reg, m_core->pc);
	}

	m_core->systemreg_latency_reg = -1;
}

static UINT32 GET_UREG(int ureg)
{
	int reg = ureg & 0xf;
	switch((ureg >> 4) & 0xf)
	{
		case 0x0:       /* R0 - R15 */
		{
			return m_core->r[reg].r;
		}

		case 0x1:
		{
			if (reg & 0x8)      /* I8 - I15 */
			{
				return m_core->dag2.i[reg & 0x7];
			}
			else                /* I0 - I7 */
			{
				return m_core->dag1.i[reg & 0x7];
			}
		}

		case 0x2:
		{
			if (reg & 0x8)      /* M8 - M15 */
			{
				INT32 r = m_core->dag2.m[reg & 0x7];
				if (r & 0x800000)   r |= 0xff000000;

				return r;
			}
			else                /* M0 - M7 */
			{
				return m_core->dag1.m[reg & 0x7];
			}
		}

		case 0x3:
		{
			if (reg & 0x8)      /* L8 - L15 */
			{
				return m_core->dag2.l[reg & 0x7];
			}
			else                /* L0 - L7 */
			{
				return m_core->dag1.l[reg & 0x7];
			}
		}

		case 0x4:
		{
			if (reg & 0x8)      /* B8 - B15 */
			{
				return m_core->dag2.b[reg & 0x7];
			}
			else                /* B0 - B7 */
			{
				return m_core->dag1.b[reg & 0x7];
			}
		}

		case 0x6:
		{
			switch(reg)
			{
				case 0x4:   return m_core->pcstk;                       /* PCSTK */
				case 0x5:   return m_core->pcstkp;                      /* PCSTKP */
				case 0x7:   return m_core->curlcntr;                    /* CURLCNTR */
				case 0x8:   return m_core->lcntr;                       /* LCNTR */
				default:    sharc_fatal("GET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;
		}

		case 0x7:
		{
			switch(reg)
			{
				case 0x0:   return m_core->ustat1;        /* USTAT1 */
				case 0x1:   return m_core->ustat2;        /* USTAT2 */
				case 0x9:   return m_core->irptl;         /* IRPTL */
				case 0xa:   return m_core->mode2;         /* MODE2 */
				case 0xb:   return m_core->mode1;         /* MODE1 */
				case 0xc:                                 /* ASTAT */
				{
					UINT32 r = m_core->astat;
					r &= (BIT(m_core->mode2, 15, 4) << FLG0_SHIFT) | ~(FLG0 | FLG1 | FLG2 | FLG3);
					for (unsigned i = 0; 4 > i; ++i)
					{
						if (!BIT(m_core->mode2, i + 15))
							r |= m_core->flag[i] << (FLG0_SHIFT + i);
					}
					return r;
				}
				case 0xd:   return m_core->imask;         /* IMASK */
				case 0xe:   return m_core->stky;          /* STKY */
				default:    sharc_fatal("GET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;
		}

		case 0xd:
		{
			switch(reg)
			{
				/* PX needs to be handled separately if the whole 48 bits are needed */
				case 0xb:   return UINT32(m_core->px);            /* PX */
				case 0xc:   return UINT16(m_core->px);            /* PX1 */
				case 0xd:   return UINT32(m_core->px >> 16);      /* PX2 */
				default:    sharc_fatal("GET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;
		}

		default:            sharc_fatal("GET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
	}
	return 0;
}

static void SET_UREG(int ureg, UINT32 data)
{
	int reg = ureg & 0xf;
	switch((ureg >> 4) & 0xf)
	{
		case 0x0:       /* R0 - R15 */
			m_core->r[reg].r = data;
			break;

		case 0x1:
			if (reg & 0x8)      /* I8 - I15 */
			{
				m_core->dag2.i[reg & 0x7] = data;
			}
			else                /* I0 - I7 */
			{
				m_core->dag1.i[reg & 0x7] = data;
			}
			break;

		case 0x2:
			if (reg & 0x8)      /* M8 - M15 */
			{
				m_core->dag2.m[reg & 0x7] = data;
			}
			else                /* M0 - M7 */
			{
				m_core->dag1.m[reg & 0x7] = data;
			}
			break;

		case 0x3:
			if (reg & 0x8)      /* L8 - L15 */
			{
				m_core->dag2.l[reg & 0x7] = data;
			}
			else                /* L0 - L7 */
			{
				m_core->dag1.l[reg & 0x7] = data;
			}
			break;

		case 0x4:
			// Note: loading B also loads the same value in I
			if (reg & 0x8)      /* B8 - B15 */
			{
				m_core->dag2.b[reg & 0x7] = data;
				m_core->dag2.i[reg & 0x7] = data;
			}
			else                /* B0 - B7 */
			{
				m_core->dag1.b[reg & 0x7] = data;
				m_core->dag1.i[reg & 0x7] = data;
			}
			break;

		case 0x6:
			switch (reg)
			{
				case 0x4:                                     /* PCSTK */
					if ((m_core->pcstkp > 0) && (m_core->pcstkp < 31))
						m_core->pcstk = data & 0x00ffffff;
					break;

				case 0x5:                                     /* PCSTKP */
					if (m_core->pcstkp < 31)
					{
						// TODO: this should take effect with a one-cycle delay
						UINT32 const prev = m_core->pcstkp;
						m_core->pcstkp = data & 0x1f;

						if (prev > 0)
							m_core->pcstack[prev - 1] = m_core->pcstk;

						if (prev < m_core->pcstkp)
						{
							if (m_core->pcstkp >= 31)
								sharc_fatal("PC Stack overflow!");

							m_core->pcstk = m_core->pcstack[m_core->pcstkp - 1];

							m_core->stky &= ~PCEM;
							if (m_core->pcstkp >= 30)
								m_core->stky |= PCFL;
						}
						else if (prev > m_core->pcstkp)
						{
							if (m_core->pcstkp > 0)
							{
								m_core->pcstk = m_core->pcstack[m_core->pcstkp - 1];
							}
							else
							{
								m_core->pcstk = 0x00ffffff;
								m_core->stky |= PCEM;
							}
							m_core->stky &= ~PCFL;
						}
					}
					break;

				case 0x7:                                     /* CURLCNTR */
					if ((m_core->lstkp > 0) && (m_core->lstkp < 7))
						m_core->curlcntr = data;
					break;

				case 0x8:                                     /* LCNTR */
					if (m_core->lstkp < 6)
						m_core->lcntr = data;
					break;

				default:    sharc_fatal("SET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;

		case 0x7:       /* system regs */
			switch(reg)
			{
				case 0x0:   m_core->ustat1 = data; break;     /* USTAT1 */
				case 0x1:   m_core->ustat2 = data; break;     /* USTAT2 */

				case 0x9:   m_core->irptl = data; break;      /* IRPTL */
				case 0xa:                                     /* MODE2 */
				{
					UINT32 const set = ~m_core->mode2 & data;
					m_core->mode2 = data;
					for (unsigned i = 0; i < 4; i++)
					{
						if (BIT(set, 15 + i))
							sharc_flag_out(i, BIT(m_core->astat, FLG0_SHIFT + i));
					}
					break;
				}

				case 0xb:                                     /* MODE1 */
					add_systemreg_write_latency_effect(reg, data, m_core->mode1);
					m_core->mode1 = data;
					break;

				case 0xc:                                     /* ASTAT */
				{
					UINT32 const flags = (m_core->astat ^ data) & (BIT(m_core->mode2, 15, 4) << FLG0_SHIFT);
					m_core->astat = data;
					for (unsigned i = 0; i < 4; i++)
					{
						if (BIT(flags, FLG0_SHIFT + i))
							sharc_flag_out(i, BIT(data, FLG0_SHIFT + i));
					}
					break;
				}

				case 0xd:                                     /* IMASK */
					check_interrupts();
					m_core->imask = data;
					break;

				case 0xe:                                     /* STKY */
					m_core->stky = (m_core->stky & (LSEM | LSOV | SSEM | SSOV | PCEM | PCFL)) | (data & ~(LSEM | LSOV | SSEM | SSOV | PCEM | PCFL));
					break;

				default:    sharc_fatal("SET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;

		case 0xd:
			switch(reg)
			{
				case 0xc:   m_core->px &= 0xffffffffffff0000U; m_core->px |= (data & 0xffff); break;        /* PX1 */
				case 0xd:   m_core->px &= 0x000000000000ffffU; m_core->px |= (UINT64)data << 16; break;     /* PX2 */
				default:    sharc_fatal("SET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
			}
			break;

		default:            sharc_fatal("SET_UREG: unknown register %08X at %08X", ureg, m_core->pc);
	}
}

/*****************************************************************************/
#define SET_FLAG_SV_LSHIFT(x, shift)    if((x) & ((UINT32)0xffffffff << shift)) m_core->astat |= SV
#define SET_FLAG_SV_RSHIFT(x, shift)    if((x) & ((UINT32)0xffffffff >> shift)) m_core->astat |= SV

#define SET_FLAG_SZ(x)                  if((x) == 0) m_core->astat |= SZ

static void SHIFT_OPERATION_IMM(int shiftop, int data, int rn, int rx)
{
	INT8 const shift = data & 0xff;
	int const bit = data & 0x3f;
	int const len = (data >> 6) & 0x3f;

	m_core->astat &= ~(SZ|SV|SS);

	switch (shiftop)
	{
		case 0x00:      /* LSHIFT Rx BY <data8>*/
		{
			if (shift < 0)
			{
				REG(rn) = (shift > -32 ) ? (UIREG(rx) >> -shift) : 0;
			}
			else
			{
				REG(rn) = (shift < 32) ? (UIREG(rx) << shift) : 0;
				if (shift > 0)
				{
					m_core->astat |= SV;
				}
			}
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x01:      /* ASHIFT Rx BY <data8> */
		{
			if (shift < 0)
			{
				REG(rn) = (INT32)REG(rx) >> ((shift > -32) ? -shift : 31);
			}
			else
			{
				REG(rn) = (shift < 32) ? ((INT32)REG(rx) << shift) : 0;
				if (shift > 0)
				{
					m_core->astat |= SV;
				}
			}
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x02:      /* ROT Rx BY <data8> */
		{
			REG(rn) = rotl32(UIREG(rx), shift);
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x08:      /* Rn = Rn OR LSHIFT Rx BY <data8> */
		{
			UINT32 r = 0;
			if (shift < 0)
			{
				r = (shift > -32 ) ? (UIREG(rx) >> -shift) : 0;
			}
			else
			{
				r = (shift < 32) ? (UIREG(rx) << shift) : 0;
				if (shift > 0)
				{
					m_core->astat |= SV;
				}
			}

			SET_FLAG_SZ(r);

			REG(rn) = REG(rn) | r;
			break;
		}

		case 0x10:      /* FEXT Rx BY <bit6>:<len6> */
		{
			if (len == 0 || bit >= 32)
				REG(rn) = 0;
			else
				REG(rn) = BIT(REG(rx), bit, std::min(len, 32));

			SET_FLAG_SZ(REG(rn));
			if (bit+len > 32)
			{
				m_core->astat |= SV;
			}
			break;
		}

		case 0x11:      /* Rn = Rn FDEP Rx BY <bit6>:<len6> */
		{
			if (len == 0 || bit >= 32)
				REG(rn) = 0;
			else
				REG(rn) = (REG(rx) & make_bitmask32(std::min(len, 32))) << bit;

			SET_FLAG_SZ(REG(rn));
			if (bit+len > 32)
			{
				m_core->astat |= SV;
			}
			break;
		}

		case 0x12:      /* FEXT Rx BY <bit6>:<len6> (Sign Extended) */
		{
			if (len == 0 || bit >= 32)
				REG(rn) = 0;
			else if (bit+len > 32)
				REG(rn) = UIREG(rx) >> bit;
			else
				REG(rn) = sext32(REG(rx) >> bit, std::min(len, 32));

			SET_FLAG_SZ(REG(rn));
			if (bit+len > 32)
			{
				m_core->astat |= SV;
			}
			break;
		}

		case 0x13:      /* FDEP Rx BY Ry <bit6>:<len6> (Sign Extended) */
		{
			if (len == 0 || bit >= 32)
				REG(rn) = 0;
			else
				REG(rn) = sext32(REG(rx), std::min(len, 32)) << bit;

			SET_FLAG_SZ(REG(rn));
			if (bit+len > 32)
			{
				m_core->astat |= SV;
			}
			break;
		}

		case 0x19:      /* Rn = Rn OR FDEP Rx BY <bit6>:<len6> */
		{
			if (len != 0 && bit < 32)
				REG(rn) |= (REG(rx) & make_bitmask32(std::min(len, 32))) << bit;

			SET_FLAG_SZ(REG(rn));
			if (bit+len > 32)
			{
				m_core->astat |= SV;
			}
			break;
		}

		case 0x30:      /* BSET Rx BY <data8> */
		{
			REG(rn) = REG(rx);
			if (data >= 0 && data < 32)
			{
				REG(rn) |= (1 << data);
			}
			else
			{
				m_core->astat |= SV;
			}
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x31:      /* BCLR Rx BY <data8> */
		{
			REG(rn) = REG(rx);
			if (data >= 0 && data < 32)
			{
				REG(rn) &= ~(1 << data);
			}
			else
			{
				m_core->astat |= SV;
			}
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x32:      /* BTGL Rx BY <data8> */
		{
			REG(rn) = REG(rx);
			if (data >= 0 && data < 32)
			{
				REG(rn) ^= (1 << data);
			}
			else
			{
				m_core->astat |= SV;
			}
			SET_FLAG_SZ(REG(rn));
			break;
		}

		case 0x33:      /* BTST Rx BY <data8> */
		{
			if (data < 32)
			{
				UINT32 r = REG(rx) & (1 << data);

				SET_FLAG_SZ(r);
			}
			else
			{
				m_core->astat |= SZ | SV;
			}
			break;
		}

		default:    sharc_fatal("SHARC: unimplemented shift operation %02X at %08X", shiftop, m_core->pc);
	}
}

// ---- compute.hxx ----
// license:BSD-3-Clause
// copyright-holders:Ville Linde
/* compute operations */


#define CLEAR_ALU_FLAGS()           do { m_core->astat &= ~(AZ | AN | AV | AC | AS | AI); } while (false)

#define SET_FLAG_AZ(r)              do { m_core->astat |= ((r) == 0) ? AZ : 0; } while (false)
#define SET_FLAG_AN(r)              do { m_core->astat |= ((r) & 0x80000000) ? AN : 0; } while (false)
#define SET_FLAG_AC_ADD(r,a,b)      do { m_core->astat |= (UINT32(r) < UINT32(a)) ? AC : 0; } while (false)
#define SET_FLAG_AC_SUB(r,a,b)      do { m_core->astat |= (UINT32(r) <= UINT32(a)) ? AC : 0; } while (false)
#define SET_FLAG_AV_ADD(r,a,b)      do { if (~((a) ^ (b)) & ((a) ^ (r)) & 0x80000000) { m_core->astat |= AV; m_core->stky |= AOS; } } while (false)
#define SET_FLAG_AV_SUB(r,a,b)      do { if (((a) ^ (b)) & ((a) ^ (r)) & 0x80000000) { m_core->astat |= AV; m_core->stky |= AOS; } } while (false)

#define CLEAR_MULTIPLIER_FLAGS()    do { m_core->astat &= ~(MN | MV | MU | MI); } while (false)

#define SET_FLAG_MN(r)              do { m_core->astat |= (((r) & 0x80000000) ? MN : 0); } while (false)
#define SET_FLAG_MV(r)              do { m_core->astat |= (((UINT32((r) >> 32) != 0) && (UINT32((r) >> 32) != 0xffffffff)) ? MV : 0); } while (false)

/* TODO: MU needs 80-bit result */
#define SET_FLAG_MU(r)              do { m_core->astat |= (((UINT32((r) >> 32) == 0) && (UINT32(r)) != 0) ? MU : 0); } while (false)

// saturate overflowed result
inline void SATURATE(UINT32 &r)                       { r = UINT32((INT32(r) >> 31) ^ 0x80000000); }

static inline bool IS_FLOAT_ZERO(UINT32 r)                { return (r & (FLOAT_EXPONENT_MASK | FLOAT_MANTISSA_MASK)) == 0; }
static inline bool IS_FLOAT_DENORMAL(UINT32 r)            { return ((r & FLOAT_EXPONENT_MASK) == 0) && ((r & FLOAT_MANTISSA_MASK) != 0); }
static inline bool IS_FLOAT_DENORMAL_OR_ZERO(UINT32 r)    { return (r & FLOAT_EXPONENT_MASK) == 0; }
static inline bool IS_FLOAT_NAN(UINT32 r)                 { return ((r & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK) && ((r & FLOAT_MANTISSA_MASK) != 0); }
static inline bool IS_FLOAT_INFINITY(UINT32 r)            { return (r & (FLOAT_EXPONENT_MASK | FLOAT_MANTISSA_MASK)) == FLOAT_INFINITY; }
static inline bool IS_FLOAT_NEGATIVE(UINT32 r)            { return (r & FLOAT_SIGN_MASK) && !IS_FLOAT_NAN(r); }

inline bool IS_FLOAT_NAN_ADD(UINT32 a, UINT32 b)
{
	bool const aemax = (a & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	bool const bemax = (b & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	return (aemax && ((a & FLOAT_MANTISSA_MASK) != 0)) || (bemax && ((b & FLOAT_MANTISSA_MASK) != 0)) || (aemax && bemax && ((a ^ b) & FLOAT_SIGN_MASK));
}

inline bool IS_FLOAT_NAN_SUB(UINT32 a, UINT32 b)
{
	bool const aemax = (a & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	bool const bemax = (b & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	return (aemax && ((a & FLOAT_MANTISSA_MASK) != 0)) || (bemax && ((b & FLOAT_MANTISSA_MASK) != 0)) || (aemax && bemax && !((a ^ b) & FLOAT_SIGN_MASK));
}

inline bool IS_FLOAT_NAN_MUL(UINT32 a, UINT32 b)
{
	bool const aemax = (a & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	bool const bemax = (b & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	return (aemax && (((a & FLOAT_MANTISSA_MASK) != 0) || IS_FLOAT_ZERO(b))) || (bemax && (((b & FLOAT_MANTISSA_MASK) != 0) || IS_FLOAT_ZERO(a)));
}

static inline UINT32 FLOAT_FLUSH_DENORMAL(UINT32 r)     { return IS_FLOAT_DENORMAL_OR_ZERO(r) ? (r & FLOAT_SIGN_MASK) : r; }

// the result of an operation, given exactly as hi + lo (two doubles), rounded once to a float
// the way MODE1 asks: to nearest even, or toward zero with TRUNCATE (the host's float maths
// only rounds to nearest). an overflow gives a signed infinity in both modes, which the callers
// turn into the largest finite under TRUNCATE
static UINT32 fp_round(double hi, double lo)
{
	union { float f; UINT32 u; } r;
	r.f = (float)hi;	// to nearest

	if (lo == 0.0 && (double)r.f == hi) return r.u;

	if (m_core->mode1 & MODE1_TRUNCATE) {
		if (fabs(hi) >= 340282366920938463463374607431768211456.0) return (hi < 0.0) ? 0xff800000 : 0x7f800000;	// 2^128
		// one step toward zero when rounding to nearest went past the exact value, or when it is
		// exact in hi but lo takes the value below it
		double d = (double)r.f;
		if (fabs(d) > fabs(hi) || (d == hi && lo != 0.0 && ((lo < 0.0) != (hi < 0.0))))
			r.u--;
		return r.u;
	}

	// to nearest: hi alone decides, but on a tie between two floats lo breaks it
	if (lo != 0.0 && (r.u & 0x7f800000) != 0x7f800000) {
		union { float f; UINT32 u; } o;
		double d = (double)r.f;
		o.u = (fabs(d) > fabs(hi)) ? r.u - 1 : r.u + 1;	// the float on the other side of hi
		if (fabs(d - hi) == fabs((double)o.f - hi)) {
			INT32 away = ((lo < 0.0) == (hi < 0.0));	// lo moves the value away from zero
			INT32 o_away = (fabs((double)o.f) > fabs(d));
			if (away == o_away) r.u = o.u;
		}
	}
	return r.u;
}

// x + y exactly, as hi + lo (two floats always add up within the double range)
static inline void fp_two_sum(double a, double b, double *hi, double *lo)
{
	double s = a + b;
	double bb = s - a;
	*hi = s;
	*lo = (a - (s - bb)) + (b - bb);
}


/*****************************************************************************/

// Mantissa lookup-table for RECIPS opcode
const UINT32 recips_mantissa_lookup[128] =
{
	0x007f8000, 0x007e0000, 0x007c0000, 0x007a0000,
	0x00780000, 0x00760000, 0x00740000, 0x00720000,
	0x00700000, 0x006f0000, 0x006d0000, 0x006b0000,
	0x006a0000, 0x00680000, 0x00660000, 0x00650000,
	0x00630000, 0x00610000, 0x00600000, 0x005e0000,
	0x005d0000, 0x005b0000, 0x005a0000, 0x00590000,
	0x00570000, 0x00560000, 0x00540000, 0x00530000,
	0x00520000, 0x00500000, 0x004f0000, 0x004e0000,
	0x004c0000, 0x004b0000, 0x004a0000, 0x00490000,
	0x00470000, 0x00460000, 0x00450000, 0x00440000,
	0x00430000, 0x00410000, 0x00400000, 0x003f0000,
	0x003e0000, 0x003d0000, 0x003c0000, 0x003b0000,
	0x003a0000, 0x00390000, 0x00380000, 0x00370000,
	0x00360000, 0x00350000, 0x00340000, 0x00330000,
	0x00320000, 0x00310000, 0x00300000, 0x002f0000,
	0x002e0000, 0x002d0000, 0x002c0000, 0x002b0000,
	0x002a0000, 0x00290000, 0x00280000, 0x00280000,
	0x00270000, 0x00260000, 0x00250000, 0x00240000,
	0x00230000, 0x00230000, 0x00220000, 0x00210000,
	0x00200000, 0x001f0000, 0x001f0000, 0x001e0000,
	0x001d0000, 0x001c0000, 0x001c0000, 0x001b0000,
	0x001a0000, 0x00190000, 0x00190000, 0x00180000,
	0x00170000, 0x00170000, 0x00160000, 0x00150000,
	0x00140000, 0x00140000, 0x00130000, 0x00120000,
	0x00120000, 0x00110000, 0x00100000, 0x00100000,
	0x000f0000, 0x000f0000, 0x000e0000, 0x000d0000,
	0x000d0000, 0x000c0000, 0x000c0000, 0x000b0000,
	0x000a0000, 0x000a0000, 0x00090000, 0x00090000,
	0x00080000, 0x00070000, 0x00070000, 0x00060000,
	0x00060000, 0x00050000, 0x00050000, 0x00040000,
	0x00040000, 0x00030000, 0x00030000, 0x00020000,
	0x00020000, 0x00010000, 0x00010000, 0x00000000,
};

// Mantissa lookup-table for RSQRTS opcode
const UINT32 rsqrts_mantissa_lookup[128] =
{
	0x00350000, 0x00330000, 0x00320000, 0x00300000,
	0x002f0000, 0x002e0000, 0x002d0000, 0x002b0000,
	0x002a0000, 0x00290000, 0x00280000, 0x00270000,
	0x00260000, 0x00250000, 0x00230000, 0x00220000,
	0x00210000, 0x00200000, 0x001f0000, 0x001e0000,
	0x001e0000, 0x001d0000, 0x001c0000, 0x001b0000,
	0x001a0000, 0x00190000, 0x00180000, 0x00170000,
	0x00160000, 0x00160000, 0x00150000, 0x00140000,
	0x00130000, 0x00130000, 0x00120000, 0x00110000,
	0x00100000, 0x00100000, 0x000f0000, 0x000e0000,
	0x000e0000, 0x000d0000, 0x000c0000, 0x000b0000,
	0x000b0000, 0x000a0000, 0x000a0000, 0x00090000,
	0x00080000, 0x00080000, 0x00070000, 0x00070000,
	0x00060000, 0x00050000, 0x00050000, 0x00040000,
	0x00040000, 0x00030000, 0x00030000, 0x00020000,
	0x00020000, 0x00010000, 0x00010000, 0x00000000,
	0x007f8000, 0x007e0000, 0x007c0000, 0x007a0000,
	0x00780000, 0x00760000, 0x00740000, 0x00730000,
	0x00710000, 0x006f0000, 0x006e0000, 0x006c0000,
	0x006a0000, 0x00690000, 0x00670000, 0x00660000,
	0x00640000, 0x00630000, 0x00620000, 0x00600000,
	0x005f0000, 0x005e0000, 0x005c0000, 0x005b0000,
	0x005a0000, 0x00590000, 0x00570000, 0x00560000,
	0x00550000, 0x00540000, 0x00530000, 0x00520000,
	0x00510000, 0x004f0000, 0x004e0000, 0x004d0000,
	0x004c0000, 0x004b0000, 0x004a0000, 0x00490000,
	0x00480000, 0x00470000, 0x00460000, 0x00450000,
	0x00450000, 0x00440000, 0x00430000, 0x00420000,
	0x00410000, 0x00400000, 0x003f0000, 0x003e0000,
	0x003e0000, 0x003d0000, 0x003c0000, 0x003b0000,
	0x003a0000, 0x003a0000, 0x00390000, 0x00380000,
	0x00370000, 0x00370000, 0x00360000, 0x00350000,
};


/*****************************************************************************/
/* ALU helpers */

/* Fx + Fy */
static SHARC_REG FADD(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN_ADD(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, y.f, &hi, &lo);
		r.r = fp_round(hi, lo);

		if (IS_FLOAT_INFINITY(r.r))
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.r = (r.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.r &= FLOAT_SIGN_MASK;
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* Fx - Fy */
static SHARC_REG FSUB(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN_SUB(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, -(double)y.f, &hi, &lo);
		r.r = fp_round(hi, lo);

		if (IS_FLOAT_INFINITY(r.r))
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.r = (r.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.r &= FLOAT_SIGN_MASK;
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* (Fx + Fy) / 2 */
static SHARC_REG FAVG(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN_ADD(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		// the exact sum halved, rounded once
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, y.f, &hi, &lo);
		r.r = fp_round(hi * 0.5, lo * 0.5);

		if (IS_FLOAT_INFINITY(r.r))
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.r = (r.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.r &= FLOAT_SIGN_MASK;
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* ABS Fx */
static SHARC_REG FABS(int fx)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		if (IS_FLOAT_DENORMAL_OR_ZERO(REG(fx)))
		{
			r.r = 0;
			m_core->astat |= AZ;
		}
		else
		{
			r.r = REG(fx) & ~FLOAT_SIGN_MASK;
		}
		m_core->astat |= (REG(fx) & FLOAT_SIGN_MASK) ? AS : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* MIN(Fx, Fy) */
static SHARC_REG FMIN(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)) || IS_FLOAT_NAN(REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		// TODO: flush denormals to zero, handle negative versus positive zero
		r.f = std::min(FREG(fx), FREG(fy));

		m_core->astat |= (r.f < 0.0f) ? AN : 0;
		m_core->astat |= (IS_FLOAT_ZERO(r.r)) ? AZ : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* MAX(Fx, Fy) */
static SHARC_REG FMAX(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)) || IS_FLOAT_NAN(REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		// TODO: flush denormals to zero, handle negative versus positive zero
		r.f = std::max(FREG(fx), FREG(fy));

		m_core->astat |= (r.f < 0.0f) ? AN : 0;
		m_core->astat |= (IS_FLOAT_ZERO(r.r)) ? AZ : 0;
	}

	m_core->astat |= AF;
	return r;
}

/* Fx + Fy,   Fx - Fy */
static SHARC_REG_PAIR FADD_FSUB(int fx, int fy)
{
	SHARC_REG_PAIR r;
	bool const xemax = (REG(fx) & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;
	bool const yemax = (REG(fy) & FLOAT_EXPONENT_MASK) == FLOAT_EXPONENT_MASK;

	if ((xemax && ((REG(fx) & FLOAT_MANTISSA_MASK) != 0)) || (yemax && (REG(fy) & FLOAT_MANTISSA_MASK) != 0))
	{
		// at least one NaN
		r.first.r = FLOAT_CANONICAL_NAN;
		r.second.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else if (!xemax || !yemax)
	{
		// neither NaN, at least one not infinity
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, y.f, &hi, &lo);
		r.first.r = fp_round(hi, lo);
		fp_two_sum(x.f, -(double)y.f, &hi, &lo);
		r.second.r = fp_round(hi, lo);

		if (IS_FLOAT_INFINITY(r.first.r))
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.first.r = (r.first.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.first.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.first.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.first.r &= FLOAT_SIGN_MASK;
		}

		if (IS_FLOAT_INFINITY(r.second.r))
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.second.r = (r.second.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.second.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.second.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.second.r &= FLOAT_SIGN_MASK;
		}

		m_core->astat |= ((r.first.r | r.second.r) & FLOAT_SIGN_MASK) ? AN : 0;
	}
	else
	{
		// both infinity
		if ((REG(fx) ^ REG(fy)) & FLOAT_SIGN_MASK)
		{
			// opposite signs - sum is NaN
			r.first.r = FLOAT_CANONICAL_NAN;
			r.second.f =  (REG(fx) & FLOAT_SIGN_MASK) | ((m_core->mode1 & MODE1_TRUNCATE) ? 0x7f7fffff : FLOAT_INFINITY);
		}
		else
		{
			// same sign - difference is NaN
			r.first.f =  (REG(fx) & FLOAT_SIGN_MASK) | ((m_core->mode1 & MODE1_TRUNCATE) ? 0x7f7fffff : FLOAT_INFINITY);
			r.second.r = FLOAT_CANONICAL_NAN;
		}

		m_core->astat |= (REG(fx) & FLOAT_SIGN_MASK) ? AN : 0;
		m_core->astat |= AV | AI;
		m_core->stky |= AVS | AIS;
	}

	m_core->astat |= AF;
	return r;
}

static UINT32 SCALB(SHARC_REG fx, int ry)
{
	UINT32 const mantissa = fx.r & FLOAT_MANTISSA_MASK;
	UINT32 const sign = fx.r & FLOAT_SIGN_MASK;

	int exponent = float_get_unbiased_exponent(fx.r);
	exponent += INT32(REG(ry));

	if (exponent > 127)
	{
		// overflow
		m_core->astat |= AV;
		return sign | FLOAT_INFINITY;
	}
	else if (exponent < -126)
	{
		// denormal
		m_core->astat |= AZ;
		return sign;
	}
	else
	{
		return sign | float_make_biased_exponent(exponent) | mantissa;
	}
}


/*****************************************************************************/
/* Multiplier helpers */

/* Fn = Fx * Fy */
static SHARC_REG FMUL(int fx, int fy)
{
	SHARC_REG r;
	if (IS_FLOAT_NAN_MUL(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= MI;
		m_core->stky |= MIS;
	}
	else
	{
		// the multiplier flushes denormal operands, and a result below the normal range to zero
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		r.r = fp_round((double)x.f * (double)y.f, 0.0);

		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? MN : 0;
		if (IS_FLOAT_INFINITY(r.r)) {
			m_core->astat |= MV;
			m_core->stky |= MVS;
			if (!IS_FLOAT_INFINITY(x.r) && !IS_FLOAT_INFINITY(y.r) && (m_core->mode1 & MODE1_TRUNCATE))
				r.r = (r.r & FLOAT_SIGN_MASK) | 0x7f7fffff;
		} else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r) && !IS_FLOAT_ZERO(x.r) && !IS_FLOAT_ZERO(y.r)) {
			m_core->astat |= MU;
			m_core->stky |= MUS;
			r.r &= FLOAT_SIGN_MASK;
		}
	}
	return r;
}


/*****************************************************************************/
/* Integer ALU operations */

/* Rn = Rx + Ry */
static void compute_add(int rn, int rx, int ry)
{
	UINT32 r = REG(rx) + REG(ry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_ADD(r, REG(rx), REG(ry));
	SET_FLAG_AC_ADD(r, REG(rx), REG(ry));

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx - Ry */
static void compute_sub(int rn, int rx, int ry)
{
	UINT32 r = REG(rx) - REG(ry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_SUB(r, REG(rx), REG(ry));
	SET_FLAG_AC_SUB(r, REG(rx), REG(ry));

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx + Ry + CI */
static void compute_add_ci(int rn, int rx, int ry)
{
	int const c = (m_core->astat & AC) ? 1 : 0;
	UINT32 r = REG(rx) + REG(ry) + c;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_ADD(r, REG(rx), REG(ry));
	SET_FLAG_AC_ADD(r, REG(rx), REG(ry));
	if ((c == 1) && (REG(ry) == 0xffffffff))
		m_core->astat |= AC;

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx - Ry + CI - 1 */
static void compute_sub_ci(int rn, int rx, int ry)
{
	int const c = (m_core->astat & AC) ? 1 : 0;
	UINT32 r = REG(rx) - REG(ry) + c - 1;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_SUB(r, REG(rx), REG(ry));
	if ((c != 0) || (REG(ry) != 0xffffffff))
		SET_FLAG_AC_SUB(r, REG(rx), REG(ry));

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* COMP(Rx, Ry) */
static void compute_comp(int rx, int ry)
{
	CLEAR_ALU_FLAGS();
	if (REG(rx) == REG(ry))
		m_core->astat |= AZ;
	else if (INT32(REG(rx)) < INT32(REG(ry)))
		m_core->astat |= AN;

	// Update ASTAT compare accumulation register
	UINT32 comp_accum = (m_core->astat >> 1) & 0x7f000000;
	if ((m_core->astat & (AZ | AN)) == 0)
		comp_accum |= 0x80000000;

	m_core->astat &= 0x00ffffff;
	m_core->astat |= comp_accum;

	m_core->astat &= ~AF;
}

/* Rn = Rx + CI */
static void compute_add_ci(int rn, int rx)
{
	int const c = (m_core->astat & AC) ? 1 : 0;
	UINT32 r = REG(rx) + c;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_ADD(r, REG(rx), 0);
	SET_FLAG_AC_ADD(r, REG(rx), 0);

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx + CI - 1 */
static void compute_sub_ci(int rn, int rx)
{
	int const c = (m_core->astat & AC) ? 1 : 0;
	UINT32 r = REG(rx) + c - 1;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_SUB(r, REG(rx), 0);
	SET_FLAG_AC_SUB(r, REG(rx), 0);

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx + 1 */
static void compute_inc(int rn, int rx)
{
	UINT32 r = REG(rx) + 1;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_ADD(r, REG(rx), 1);
	SET_FLAG_AC_ADD(r, REG(rx), 1);

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx - 1 */
static void compute_dec(int rn, int rx)
{
	UINT32 r = REG(rx) - 1;

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_SUB(r, REG(rx), 1);
	SET_FLAG_AC_SUB(r, REG(rx), 1);

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = -Rx */
static void compute_neg(int rn, int rx)
{
	UINT32 r = -INT32(REG(rx));

	CLEAR_ALU_FLAGS();
	SET_FLAG_AV_SUB(r, 0, REG(rx));
	SET_FLAG_AC_SUB(r, 0, REG(rx));

	if ((m_core->mode1 & MODE1_ALUSAT) && (m_core->astat & AV))
		SATURATE(r);

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = ABS Rx */
static void compute_abs(int rn, int rx)
{
	UINT32 r = abs(INT32(REG(rx)));

	CLEAR_ALU_FLAGS();
	if (INT32(r) < 0)
	{
		m_core->astat |= AV;
		m_core->stky |= AOS;
		if (m_core->mode1 & MODE1_ALUSAT)
			r = 0x7fffffff;
	}

	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);
	m_core->astat |= (INT32(REG(rx)) < 0) ? AS : 0;

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = PASS Rx */
static void compute_pass(int rn, int rx)
{
	CLEAR_ALU_FLAGS();
	/* TODO: floating-point extension field is set to 0 */

	REG(rn) = REG(rx);
	if (REG(rn) == 0)
		m_core->astat |= AZ;
	if (REG(rn) & 0x80000000)
		m_core->astat |= AN;

	m_core->astat &= ~AF;
}

/* Rn = Rx AND Ry */
static void compute_and(int rn, int rx, int ry)
{
	UINT32 const r = REG(rx) & REG(ry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx OR Ry */
static void compute_or(int rn, int rx, int ry)
{
	UINT32 const r = REG(rx) | REG(ry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = Rx XOR Ry */
static void compute_xor(int rn, int rx, int ry)
{
	UINT32 const r = REG(rx) ^ REG(ry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = NOT Rx */
static void compute_not(int rn, int rx)
{
	UINT32 const r = ~REG(rx);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = MIN(Rx, Ry) */
static void compute_min(int rn, int rx, int ry)
{
	UINT32 const r = std::min(INT32(REG(rx)), INT32(REG(ry)));

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = MAX(Rx, Ry) */
static void compute_max(int rn, int rx, int ry)
{
	UINT32 const r = std::max(INT32(REG(rx)), INT32(REG(ry)));

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}

/* Rn = CLIP Rx BY Ry */
static void compute_clip(int rn, int rx, int ry)
{
	const INT32 absry = abs(INT32(REG(ry)));
	const UINT32 r = sharc_clamp(INT32(REG(rx)), -absry, absry);

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r);
	SET_FLAG_AZ(r);

	REG(rn) = r;
	m_core->astat &= ~AF;
}


/*****************************************************************************/
/* Floating-point ALU operations */

/* Fn = Fx + Fy */
static void compute_fadd(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FADD(fx, fy).f;
}

/* Fn = Fx - Fy */
static void compute_fsub(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FSUB(fx, fy).f;
}

/* Fn = ABS(Fx + Fy) */
static void compute_fadd_abs(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN_ADD(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, y.f, &hi, &lo);
		r.r = fp_round(hi, lo) & ~FLOAT_SIGN_MASK;

		if (r.r == FLOAT_EXPONENT_MASK) // sign bit won't be set, avoid redundant masking
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.r = 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.r = 0;
		}
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}

/* Fn = ABS(Fx - Fy) */
static void compute_fsub_abs(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN_SUB(REG(fx), REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		SHARC_REG x, y;
		x.r = FLOAT_FLUSH_DENORMAL(REG(fx));
		y.r = FLOAT_FLUSH_DENORMAL(REG(fy));
		double hi, lo;
		fp_two_sum(x.f, -(double)y.f, &hi, &lo);
		r.r = fp_round(hi, lo) & ~FLOAT_SIGN_MASK;

		if (r.r == FLOAT_EXPONENT_MASK) // sign bit won't be set, avoid redundant masking
		{
			m_core->astat |= AV;
			m_core->stky |= AVS;
			if (m_core->mode1 & MODE1_TRUNCATE)
				r.r = 0x7f7fffff;
		}
		else if (IS_FLOAT_DENORMAL_OR_ZERO(r.r))
		{
			m_core->astat |= AZ;
			m_core->stky |= ((r.r & FLOAT_MANTISSA_MASK) != 0) ? AUS : 0;
			r.r = 0;
		}
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}

/* Fn = (Fx + Fy) / 2 */
static void compute_favg(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FAVG(fx, fy).f;
}

/* COMP(Fx, Fy) */
static void compute_fcomp(int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	if (IS_FLOAT_NAN(REG(fx)) || IS_FLOAT_NAN(REG(fy)))
	{
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		if (FREG(fx) == FREG(fy))
			m_core->astat |= AZ;
		else if (FREG(fx) < FREG(fy))
			m_core->astat |= AN;
	}

	// Update ASTAT compare accumulation register
	// TODO: confirm whether this is set for unordered operands
	UINT32 comp_accum = (m_core->astat >> 1) & 0x7f000000;
	if ((m_core->astat & (AZ | AN)) == 0)
		comp_accum |= 0x80000000;

	m_core->astat &= 0x00ffffff;
	m_core->astat |= comp_accum;

	m_core->astat |= AF;
}

/* Fn = -Fx */
static void compute_fneg(int fn, int fx)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		if (IS_FLOAT_DENORMAL_OR_ZERO(REG(fx)))
		{
			r.r = ~REG(fx) & FLOAT_SIGN_MASK;
			m_core->astat |= AZ;
		}
		else
		{
			r.r = REG(fx) ^ FLOAT_SIGN_MASK;
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}

/* Fn = ABS Fx */
static void compute_fabs(int fn, int fx)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FABS(fx).f;
}

/* Fn = PASS Fx */
static void compute_fpass(int fn, int fx)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		if (IS_FLOAT_DENORMAL_OR_ZERO(REG(fx)))
		{
			r.r = REG(fx) & FLOAT_SIGN_MASK;
			m_core->astat |= AZ;
		}
		else
		{
			r.r = REG(fx);
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}

/* Fn = SCALB Fx BY Fy */
static void compute_scalb(int fn, int fx, int ry)
{
	// verified
	SHARC_REG r;
	CLEAR_ALU_FLAGS();

	if (IS_FLOAT_NAN(REG(fx)))
	{
		m_core->astat |= AI;
		m_core->stky |= AIS;

		REG(fn) = FLOAT_CANONICAL_NAN;
	}
	else
	{
		r.r = SCALB(m_core->r[fx], ry);

		// AN
		SET_FLAG_AN(r.r);
		// AZ
		m_core->astat |= IS_FLOAT_ZERO(r.r) ? AZ : 0;
		// AUS
		m_core->stky |= (IS_FLOAT_DENORMAL(r.r)) ? AUS : 0;

		FREG(fn) = r.f;
	}
	m_core->astat |= AF;
}

/* Rn = LOGB Fx */
static void compute_logb(int rn, int fx)
{
	// verified
	UINT32 r = REG(fx);

	CLEAR_ALU_FLAGS();

	if (IS_FLOAT_INFINITY(REG(fx)))
	{
		REG(rn) = FLOAT_INFINITY;

		m_core->astat |= AV;
	}
	else if (IS_FLOAT_ZERO(REG(fx)))
	{
		REG(rn) = FLOAT_SIGN_MASK | FLOAT_INFINITY;

		m_core->astat |= AV;
	}
	else if (IS_FLOAT_NAN(REG(fx)))
	{
		REG(rn) = FLOAT_CANONICAL_NAN;

		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		int exponent = float_get_unbiased_exponent(r);

		// AN
		SET_FLAG_AN(exponent);
		// AZ
		SET_FLAG_AZ(exponent);

		REG(rn) = exponent;
	}
	m_core->astat |= AF;
}

/* Rn = FIX Fx BY Ry */
static void compute_fix_scaled(int rn, int fx, int ry)
{
	INT32 alu_i;
	SHARC_REG r_alu;

	r_alu.r = SCALB(m_core->r[fx], ry);
	if (m_core->mode1 & MODE1_TRUNCATE)
	{
		alu_i = INT32(floorf(r_alu.f));
	}
	else
	{
		alu_i = INT32(nearbyintf(r_alu.f)); // assume rounding mode is set to FE_TONEAREST
	}

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(alu_i);
	// AZ
	SET_FLAG_AZ(alu_i);
	// AU
	m_core->stky |= (IS_FLOAT_DENORMAL(r_alu.r)) ? AUS : 0;
	// AI
	m_core->astat |= (IS_FLOAT_NAN(REG(fx))) ? AI : 0;
	/* TODO: AV flag */

	REG(rn) = alu_i;
	m_core->astat |= AF;
}

/* Rn = FIX Fx */
static void compute_fix(int rn, int fx)
{
	INT32 alu_i;
	SHARC_REG r_alu;

	r_alu.f = FREG(fx);
	if (m_core->mode1 & MODE1_TRUNCATE)
	{
		alu_i = INT32(floorf(r_alu.f));
	}
	else
	{
		alu_i = INT32(nearbyintf(r_alu.f)); // assume rounding mode is set to FE_TONEAREST
	}

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(alu_i);
	// AZ
	SET_FLAG_AZ(alu_i);
	// AU
	m_core->stky |= (IS_FLOAT_DENORMAL(r_alu.r)) ? AUS : 0;
	// AI
	m_core->astat |= (IS_FLOAT_NAN(REG(fx))) ? AI : 0;
	/* TODO: AV flag */

	REG(rn) = alu_i;
	m_core->astat |= AF;
}

/* Fn = FLOAT Rx BY Ry */
static void compute_float_scaled(int fn, int rx, int ry)
{
	SHARC_REG x;
	x.r = fp_round((double)(INT32)REG(rx), 0.0);

	// verified
	CLEAR_ALU_FLAGS();

	REG(fn) = SCALB(x, ry);

	// AN
	SET_FLAG_AN(REG(fn));
	// AZ
	m_core->astat |= IS_FLOAT_DENORMAL_OR_ZERO(REG(fn)) ? AZ : 0;
	// AU
	m_core->stky |= IS_FLOAT_DENORMAL(REG(fn)) ? AUS : 0;

	m_core->astat |= AF;
}

/* Fn = FLOAT Rx */
static void compute_float(int fn, int rx)
{
	// verified
	REG(fn) = fp_round((double)(INT32)REG(rx), 0.0);

	CLEAR_ALU_FLAGS();
	// AN
	SET_FLAG_AN(REG(fn));
	// AZ
	m_core->astat |= IS_FLOAT_DENORMAL_OR_ZERO(REG(fn)) ? AZ : 0;
	// AUS
	m_core->stky |= IS_FLOAT_DENORMAL(REG(fn)) ? AUS : 0;
	/* TODO: AV flag */

	m_core->astat |= AF;
}

/* Fn = RECIPS Fx */
static void compute_recips(int fn, int fx)
{
	// verified
	UINT32 r;

	CLEAR_ALU_FLAGS();

	if (IS_FLOAT_NAN(REG(fx)))
	{
		// NaN
		r = FLOAT_CANONICAL_NAN;

		// AI
		m_core->astat |= AI;

		// AIS
		m_core->stky |= AIS;
	}
	else if (IS_FLOAT_ZERO(REG(fx)))
	{
		// +- Zero
		r = (REG(fx) & FLOAT_SIGN_MASK) | FLOAT_INFINITY;

		m_core->astat |= AV;
	}
	else
	{
		UINT32 mantissa = REG(fx) & FLOAT_MANTISSA_MASK;
		UINT32 sign = REG(fx) & FLOAT_SIGN_MASK;

		int res_exponent = -float_get_unbiased_exponent(REG(fx)) - 1;

		UINT32 res_mantissa = recips_mantissa_lookup[mantissa >> 16];

		if (res_exponent > 125 || res_exponent < -126)
		{
			res_exponent = 0;
			res_mantissa = 0;
		}
		else
		{
			res_exponent = (res_exponent + FLOAT_EXPONENT_BIAS) & 0xff;
		}

		r = sign | (UINT32(res_exponent) << FLOAT_EXPONENT_SHIFT) | res_mantissa;

		SET_FLAG_AN(REG(fx));
		// AZ
		m_core->astat |= (IS_FLOAT_ZERO(r)) ? AZ : 0;
	}

	REG(fn) = r;
	m_core->astat |= AF;
}

/* Fn = RSQRTS Fx */
static void compute_rsqrts(int fn, int fx)
{
	// verified
	UINT32 r;

	if (UINT32(REG(fx)) > 0x80000000)
	{
		// non-zero negative
		r = FLOAT_CANONICAL_NAN;
	}
	else if (IS_FLOAT_NAN(REG(fx)))
	{
		// NaN
		r = FLOAT_CANONICAL_NAN;
	}
	else
	{
		UINT32 mantissa = REG(fx) & 0xffffff;   // mantissa + LSB of biased exponent
		UINT32 sign = REG(fx) & FLOAT_SIGN_MASK;

		INT32 res_exponent = -(float_get_unbiased_exponent(REG(fx)) >> 1) - 1;

		UINT32 res_mantissa = rsqrts_mantissa_lookup[mantissa >> 17];

		r = sign | float_make_biased_exponent(res_exponent) | res_mantissa;
	}

	CLEAR_ALU_FLAGS();
	// AN
	m_core->astat |= (REG(fx) == 0x80000000) ? AN : 0;
	// AZ & AV
	m_core->astat |= (IS_FLOAT_ZERO(r)) ? AZ : 0;
	m_core->astat |= (IS_FLOAT_ZERO(REG(fx))) ? AV : 0;
	// AI
	m_core->astat |= (IS_FLOAT_NAN(REG(fx)) || (REG(fx) & FLOAT_SIGN_MASK)) ? AI : 0;
	// AIS
	if (m_core->astat & AI)   m_core->stky |= AIS;

	REG(fn) = r;
	m_core->astat |= AF;
}

/* Fn = COPYSIGN(Fx, Fy) */
static void compute_fcopysign(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)) || IS_FLOAT_NAN(REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		r.r = REG(fy) & FLOAT_SIGN_MASK;
		m_core->astat |= r.r ? AN : 0; // only the sign bit is set here so it avoids need to mask
		if (IS_FLOAT_DENORMAL_OR_ZERO(REG(fx)))
			m_core->astat |= AZ;
		else
			r.r |= REG(fx) & ~FLOAT_SIGN_MASK;
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}

/* Fn = MIN(Fx, Fy) */
static void compute_fmin(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FMIN(fx, fy).f;
}

/* Fn = MAX(Fx, Fy) */
static void compute_fmax(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	FREG(fn) = FMAX(fx, fy).f;
}

/* Fn = CLIP Fx BY Fy */
static void compute_fclip(int fn, int fx, int fy)
{
	CLEAR_ALU_FLAGS();

	SHARC_REG r;
	if (IS_FLOAT_NAN(REG(fx)) || IS_FLOAT_NAN(REG(fy)))
	{
		r.r = FLOAT_CANONICAL_NAN;
		m_core->astat |= AI;
		m_core->stky |= AIS;
	}
	else
	{
		if (IS_FLOAT_DENORMAL_OR_ZERO(REG(fx)) || IS_FLOAT_DENORMAL_OR_ZERO(REG(fy)))
		{
			r.r = REG(fx) & FLOAT_SIGN_MASK;
			m_core->astat |= AZ;
		}
		else
		{
			SHARC_REG absry, negabsry;
			absry.r = REG(fy) & ~FLOAT_SIGN_MASK;
			negabsry.r = REG(fy) | FLOAT_SIGN_MASK;
			r.f = sharc_clamp(FREG(fx), negabsry.f, absry.f);
			m_core->astat |= IS_FLOAT_ZERO(r.r) ? AZ : 0;
		}
		m_core->astat |= (r.r & FLOAT_SIGN_MASK) ? AN : 0;
	}

	FREG(fn) = r.f;
	m_core->astat |= AF;
}


/*****************************************************************************/
/* Multiplier opcodes */

/* Rn = (unsigned)Rx * (unsigned)Ry, integer, no rounding */
static void compute_mul_uuin(int rn, int rx, int ry)
{
	UINT64 r = mulu_32x32(REG(rx), REG(ry));

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(UINT32(r));
	SET_FLAG_MV(r);
	SET_FLAG_MU(r);

	REG(rn) = UINT32(r);
}

/* Rn = (signed)Rx * (signed)Ry, integer, no rounding */
static void compute_mul_ssin(int rn, int rx, int ry)
{
	UINT64 r = mul_32x32(REG(rx), REG(ry));

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(UINT32(r));
	SET_FLAG_MV(r);
	SET_FLAG_MU(r);

	REG(rn) = UINT32(r);
}

/* MRF + (signed)Rx * (signed)Ry, integer, no rounding */
static UINT32 compute_mrf_plus_mul_ssin(int rx, int ry)
{
	UINT64 r = m_core->mrf + mul_32x32(REG(rx), REG(ry));

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(UINT32(r));
	SET_FLAG_MV(r);
	SET_FLAG_MU(r);

	return UINT32(r);
}

/* MRB + (signed)Rx * (signed)Ry, integer, no rounding */
static UINT32 compute_mrb_plus_mul_ssin(int rx, int ry)
{
	INT64 r = m_core->mrb + mul_32x32(REG(rx), REG(ry));

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(UINT32(r));
	SET_FLAG_MV(r);
	SET_FLAG_MU(r);

	return UINT32(r);
}

/* Fn = Fx * Fy */
static void compute_fmul(int fn, int fx, int fy)
{
	CLEAR_MULTIPLIER_FLAGS();
	FREG(fn) = FMUL(fx, fy).f;
}

/*****************************************************************************/

/* multi function opcodes */

/* integer*/
static void compute_multi_mr_to_reg(int ai, int rk)
{
	switch (ai)
	{
		case 0:     SET_UREG(rk, UINT32(m_core->mrf)); break;
		case 1:     SET_UREG(rk, UINT32(m_core->mrf >> 32)); break;
		case 2:     sharc_fatal("SHARC: tried to load MR2F\n"); break;
		case 4:     SET_UREG(rk, UINT32(m_core->mrb)); break;
		case 5:     SET_UREG(rk, UINT32(m_core->mrb >> 32)); break;
		case 6:     sharc_fatal("SHARC: tried to load MR2B\n"); break;
		default:    sharc_fatal("SHARC: unknown ai %d in mr_to_reg\n", ai);
	}

	CLEAR_MULTIPLIER_FLAGS();
}

static void compute_multi_reg_to_mr(int ai, int rk)
{
	switch (ai)
	{
		case 0:     m_core->mrf &= ~0xffffffff; m_core->mrf |= GET_UREG(rk); break;
		case 1:     m_core->mrf &= 0xffffffff; m_core->mrf |= UINT64(GET_UREG(rk)) << 32; break;
		case 2:     sharc_fatal("SHARC: tried to write MR2F\n"); break;
		case 4:     m_core->mrb &= ~0xffffffff; m_core->mrb |= GET_UREG(rk); break;
		case 5:     m_core->mrb &= 0xffffffff; m_core->mrb |= UINT64(GET_UREG(rk)) << 32; break;
		case 6:     sharc_fatal("SHARC: tried to write MR2B\n"); break;
		default:    sharc_fatal("SHARC: unknown ai %d in reg_to_mr\n", ai);
	}

	CLEAR_MULTIPLIER_FLAGS();
}

/* Ra = Rx + Ry,   Rs = Rx - Ry */
static void compute_dual_add_sub(int ra, int rs, int rx, int ry)
{
	UINT32 r_add = REG(rx) + REG(ry);
	UINT32 r_sub = REG(rx) - REG(ry);
	bool const av_add = ~(REG(rx) ^ REG(ry)) & (REG(rx) ^ r_add) & 0x80000000;
	bool const av_sub = (REG(rx) ^ REG(ry)) & (REG(rx) ^ r_sub) & 0x80000000;

	CLEAR_ALU_FLAGS();
	if (av_add || av_sub)
	{
		m_core->astat |= AV;
		m_core->stky |= AOS;
	}
	m_core->astat |= ((r_add < UINT32(REG(rx))) || (r_sub <= UINT32(REG(rx)))) ? AC : 0;

	if (m_core->mode1 & MODE1_ALUSAT)
	{
		if (av_add) SATURATE(r_add);
		if (av_sub) SATURATE(r_sub);
	}

	m_core->astat |= ((r_add == 0) || (r_sub == 0)) ? AZ : 0;
	m_core->astat |= ((r_add | r_sub) & 0x80000000) ? AN : 0;

	REG(ra) = r_add;
	REG(rs) = r_sub;

	m_core->astat &= ~AF;
}

/* Rm = (signed)Rxm * (signed)Rym, fractional, rounding,   Ra = Rxa + Rya */
static void compute_mul_ssfr_add(int rm, int rxm, int rym, int ra, int rxa, int rya)
{
	UINT32 r_mul = (UINT32)mul_32x32_shift(REG(rxm), REG(rym), 31);
	UINT32 r_add = REG(rxa) + REG(rya);

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(r_mul);
	/* TODO: MV flag */
	/* TODO: MU flag */
	/* TODO: MI flag */

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r_add);
	SET_FLAG_AZ(r_add);
	SET_FLAG_AV_ADD(r_add, REG(rxa), REG(rya));
	SET_FLAG_AC_ADD(r_add, REG(rxa), REG(rya));


	REG(rm) = r_mul;
	REG(ra) = r_add;

	m_core->astat &= ~AF;
}

/* Rm = (signed)Rxm * (signed)Rym, fractional, rounding,   Ra = Rxa - Rya */
static void compute_mul_ssfr_sub(int rm, int rxm, int rym, int ra, int rxa, int rya)
{
	UINT32 r_mul = (UINT32)mul_32x32_shift(REG(rxm), REG(rym), 31);
	UINT32 r_sub = REG(rxa) - REG(rya);

	CLEAR_MULTIPLIER_FLAGS();
	SET_FLAG_MN(r_mul);
	/* TODO: MV flag */
	/* TODO: MU flag */
	/* TODO: MI flag */

	CLEAR_ALU_FLAGS();
	SET_FLAG_AN(r_sub);
	SET_FLAG_AZ(r_sub);
	SET_FLAG_AV_SUB(r_sub, REG(rxa), REG(rya));
	SET_FLAG_AC_SUB(r_sub, REG(rxa), REG(rya));


	REG(rm) = r_mul;
	REG(ra) = r_sub;

	m_core->astat &= ~AF;
}


/*****************************************************************************/
/* Dual add/subtract */

/* Fa = Fx + Fy,   Fs = Fx - Fy */
static void compute_dual_fadd_fsub(int fa, int fs, int fx, int fy)
{
	CLEAR_ALU_FLAGS();
	SHARC_REG_PAIR rp = FADD_FSUB(fx, fy);
	FREG(fa) = rp.first.f;
	FREG(fs) = rp.second.f;
}


/*****************************************************************************/
/* Floating-point multiplication and ALU operation */

/* Fm = Fxm * Fym,   Fa = Fxa + Fya */
static void compute_fmul_fadd(int fm, int fxm, int fym, int fa, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FADD(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}

/* Fm = Fxm * Fym,   Fa = Fxa - Fya */
static void compute_fmul_fsub(int fm, int fxm, int fym, int fa, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FSUB(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}

/* Fm = Fxm * Fym,   Fa = FLOAT Rxa BY Rya */
static void compute_fmul_float_scaled(int fm, int fxm, int fym, int fa, int rxa, int rya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);

	SHARC_REG x;
	SHARC_REG r_alu;

	x.f = float(INT32(REG(rxa)));

	r_alu.r = SCALB(x, rya);

	m_core->astat |= (r_alu.f < 0.0f) ? AN : 0;
	// AZ
	m_core->astat |= IS_FLOAT_DENORMAL_OR_ZERO(r_alu.r) ? AZ : 0;
	// AU
	m_core->stky |= IS_FLOAT_DENORMAL(r_alu.r) ? AUS : 0;
	/* TODO: set AV if overflowed */

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
	m_core->astat |= AF;
}

/* Fm = Fxm * Fym,   Ra = FIX Fxa BY Rya */
static void compute_fmul_fix_scaled(int fm, int fxm, int fym, int ra, int fxa, int rya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);

	INT32 alu_i;
	SHARC_REG r_alu;

	r_alu.r = SCALB(m_core->r[fxa], rya);

	if (m_core->mode1 & MODE1_TRUNCATE)
	{
		alu_i = INT32(r_alu.f);
	}
	else
	{
		alu_i = INT32(nearbyintf(r_alu.f)); // assume rounding mode is set to FE_TONEAREST
	}

	SET_FLAG_AN(alu_i);
	// AZ
	SET_FLAG_AZ(alu_i);
	// AU
	m_core->stky |= (IS_FLOAT_DENORMAL(r_alu.r)) ? AUS : 0;
	// AI
	m_core->astat |= (IS_FLOAT_NAN(REG(fxa))) ? AI : 0;
	/* TODO: AV flag */

	FREG(fm) = r_mul.f;
	REG(ra) = alu_i;
	m_core->astat |= AF;
}

static void compute_fmul_favg(int fm, int fxm, int fym, int fa, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FAVG(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}

static void compute_fmul_fabs(int fm, int fxm, int fym, int fa, int fxa)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FABS(fxa);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}

/* Fm = Fxm * Fym,   Fa = MAX(Fxa, Fya) */
static void compute_fmul_fmax(int fm, int fxm, int fym, int fa, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FMAX(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}


/* Fm = Fxm * Fym,   Fa = MIN(Fxa, Fya) */
static void compute_fmul_fmin(int fm, int fxm, int fym, int fa, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG r_alu = FMIN(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = r_alu.f;
}


/*****************************************************************************/
/* Multiplication and dual add/subtract */

/* Fm = Fxm * Fym,   Fa = Fxa + Fya,   Fs = Fxa - Fya */
static void compute_fmul_dual_fadd_fsub(int fm, int fxm, int fym, int fa, int fs, int fxa, int fya)
{
	CLEAR_MULTIPLIER_FLAGS();
	CLEAR_ALU_FLAGS();

	SHARC_REG r_mul = FMUL(fxm, fym);
	SHARC_REG_PAIR rp = FADD_FSUB(fxa, fya);

	FREG(fm) = r_mul.f;
	FREG(fa) = rp.first.f;
	FREG(fs) = rp.second.f;
}



static void COMPUTE(UINT32 opcode)
{
	int const op = (opcode >> 12) & 0xff;
	int const cu = (opcode >> 20) & 0x3;
	int const rn = (opcode >> 8) & 0xf;
	int const rx = (opcode >> 4) & 0xf;
	int const ry = (opcode >> 0) & 0xf;
	//int const rs = op_get_rs(opcode);
	//int const ra = op_get_ra(opcode);
	//int const rm = rs;

	if (opcode & 0x400000)       /* Multi-function opcode */
	{
		int const fm = (opcode >> 12) & 0xf;
		int const fa = (opcode >> 8) & 0xf;
		int const fxm = (opcode >> 6) & 0x3;          // registers 0 - 3
		int const fym = ((opcode >> 4) & 0x3) + 4;    // registers 4 - 7
		int const fxa = ((opcode >> 2) & 0x3) + 8;    // registers 8 - 11
		int const fya = (opcode & 0x3) + 12;          // registers 12 - 15

		int const multiop = (opcode >> 16) & 0x3f;
		switch (multiop)
		{
			case 0x00:      compute_multi_mr_to_reg(op & 0xf, rn); break;
			case 0x01:      compute_multi_reg_to_mr(op & 0xf, rn); break;

			case 0x04:      /* Rm = Rxm * Rym (SSFR),   Ra = Rxa + Rya */
				compute_mul_ssfr_add(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x05:      /* Rm = Rxm * Rym (SSFR),   Ra = Rxa - Rya */
				compute_mul_ssfr_sub(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x18:      /* Fm = Fxm * Fym,   Fa = Fxa + Fya */
				compute_fmul_fadd(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x19:      /* Fm = Fxm * Fym,   Fa = Fxa - Fya */
				compute_fmul_fsub(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x1a:      /* Fm = Fxm * Fym,   Fa = FLOAT Fxa BY Rya */
				compute_fmul_float_scaled(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x1b:      /* Fm = Fxm * Fym,   Ra = FIX Fxa BY Rya */
				compute_fmul_fix_scaled(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x1c:      /* Fm = Fxm * Fym,   Fa = (Fxa + Fya) / 2 */
				compute_fmul_favg(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x1d:      /* Fm = Fxm * Fym,   Fa = ABS Fxa */
				compute_fmul_fabs(fm, fxm, fym, fa, fxa);
				break;

			case 0x1e:      /* Fm = Fxm * Fym,   Fa = MAX(Fxa, Fya) */
				compute_fmul_fmax(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x1f:      /* Fm = Fxm * Fym,   Fa = MIN(Fxa, Fya) */
				compute_fmul_fmin(fm, fxm, fym, fa, fxa, fya);
				break;

			case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
			case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3e: case 0x3f:
			{
				/* Parallel Multiplier & Dual Add/Subtract */
				/* Floating-point */
				int const fs = (opcode >> 16) & 0xf;
				compute_fmul_dual_fadd_fsub(fm, fxm, fym, fa, fs, fxa, fya);
				break;
			}

			default:
				sharc_fatal("compute: multi-function opcode %02X not implemented ! (%08X, %08X)", multiop, m_core->pc, opcode);
		}
	}
	else                        /* Single-function opcode */
	{
		switch (cu)
		{
			/* ALU operations */
			case 0:
			{
				switch (op)
				{
					case 0x01:      compute_add(rn, rx, ry); break;
					case 0x02:      compute_sub(rn, rx, ry); break;
					case 0x05:      compute_add_ci(rn, rx, ry); break;
					case 0x06:      compute_sub_ci(rn, rx, ry); break;
					case 0x0a:      compute_comp(rx, ry); break;
					case 0x21:      compute_pass(rn, rx); break;
					case 0x22:      compute_neg(rn, rx); break;
					case 0x25:      compute_add_ci(rn, rx); break;
					case 0x26:      compute_sub_ci(rn, rx); break;
					case 0x29:      compute_inc(rn, rx); break;
					case 0x2a:      compute_dec(rn, rx); break;
					case 0x30:      compute_abs(rn, rx); break;
					case 0x40:      compute_and(rn, rx, ry); break;
					case 0x41:      compute_or(rn, rx, ry); break;
					case 0x42:      compute_xor(rn, rx, ry); break;
					case 0x43:      compute_not(rn, rx); break;
					case 0x61:      compute_min(rn, rx, ry); break;
					case 0x62:      compute_max(rn, rx, ry); break;
					case 0x63:      compute_clip(rn, rx, ry); break;
					case 0x81:      compute_fadd(rn, rx, ry); break;
					case 0x82:      compute_fsub(rn, rx, ry); break;
					case 0x89:      compute_favg(rn, rx, ry); break;
					case 0x8a:      compute_fcomp(rx, ry); break;
					case 0x91:      compute_fadd_abs(rn, rx, ry); break;
					case 0x92:      compute_fsub_abs(rn, rx, ry); break;
					case 0xa1:      compute_fpass(rn, rx); break;
					case 0xa2:      compute_fneg(rn, rx); break;
					case 0xb0:      compute_fabs(rn, rx); break;
					case 0xbd:      compute_scalb(rn, rx, ry); break;
					case 0xc1:      compute_logb(rn, rx); break;
					case 0xc4:      compute_recips(rn, rx); break;
					case 0xc5:      compute_rsqrts(rn, rx); break;
					case 0xc9:      compute_fix(rn, rx); break;
					case 0xca:      compute_float(rn, rx); break;
					case 0xd9:      compute_fix_scaled(rn, rx, ry); break;
					case 0xda:      compute_float_scaled(rn, rx, ry); break;
					case 0xe0:      compute_fcopysign(rn, rx, ry); break;
					case 0xe1:      compute_fmin(rn, rx, ry); break;
					case 0xe2:      compute_fmax(rn, rx, ry); break;
					case 0xe3:      compute_fclip(rn, rx, ry); break;

					case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
					case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f:
					{
						/* Fixed-point Dual Add/Subtract */
						int const rs = op_get_rs(opcode);
						int const ra = op_get_ra(opcode);
						compute_dual_add_sub(ra, rs, rx, ry);
						break;
					}

					case 0xf0: case 0xf1: case 0xf2: case 0xf3: case 0xf4: case 0xf5: case 0xf6: case 0xf7:
					case 0xf8: case 0xf9: case 0xfa: case 0xfb: case 0xfc: case 0xfd: case 0xfe: case 0xff:
					{
						/* Floating-point Dual Add/Subtract */
						int const rs = op_get_rs(opcode);
						int const ra = op_get_ra(opcode);
						compute_dual_fadd_fsub(ra, rs, rx, ry);
						break;
					}

					default:        sharc_fatal("compute: unimplemented ALU operation %02X (%08X, %08X)", op, m_core->pc, opcode);
				}
				break;
			}


			/* Multiplier operations */
			case 1:
			{
				switch(op)
				{
					case 0x14:      m_core->mrf = 0; break;
					case 0x16:      m_core->mrb = 0; break;

					case 0x30:      compute_fmul(rn, rx, ry); break;
					case 0x40:      compute_mul_uuin(rn, rx, ry); break;
					case 0x70:      compute_mul_ssin(rn, rx, ry); break;

					case 0xb0:      REG(rn) = compute_mrf_plus_mul_ssin(rx, ry); break;
					case 0xb2:      REG(rn) = compute_mrb_plus_mul_ssin(rx, ry); break;

					default:
						sharc_fatal("compute: multiplier operation %02X not implemented ! (%08X, %08X)", op, m_core->pc, opcode);
				}
				break;
			}


			/* Shifter operations */
			case 2:
			{
				m_core->astat &= ~(SZ|SV|SS);

				switch (op >> 2)
				{
					case 0x00:      /* LSHIFT Rx BY Ry*/
					{
						int const shift = REG(ry);
						if (shift < 0)
						{
							REG(rn) = (shift > -32 ) ? (UIREG(rx) >> -shift) : 0;
						}
						else
						{
							REG(rn) = (shift < 32) ? (UIREG(rx) << shift) : 0;
							if (shift > 0)
							{
								m_core->astat |= SV;
							}
						}
						SET_FLAG_SZ(REG(rn));
						break;
					}

					case 0x02:      /* ROT Rx BY Ry */
					{
						int const shift = REG(ry);
						REG(rn) = rotl32(UIREG(rx), shift);
						if (shift > 0)
						{
							m_core->astat |= SV;
						}
						SET_FLAG_SZ(REG(rn));
						break;
					}

					case 0x08:      /* Rn = Rn OR LSHIFT Rx BY Ry*/
					{
						INT8 const shift = REG(ry);
						if (shift < 0)
						{
							REG(rn) = REG(rn) | ((shift > -32 ) ? (REG(rx) >> -shift) : 0);
						}
						else
						{
							REG(rn) = REG(rn) | ((shift < 32) ? (REG(rx) << shift) : 0);
							if (shift > 0)
							{
								m_core->astat |= SV;
							}
						}
						SET_FLAG_SZ(REG(rn));
						break;
					}

					case 0x10:      /* FEXT Rx BY Ry */
					{
						int const bit = REG(ry) & 0x3f;
						int const len = (REG(ry) >> 6) & 0x3f;
						if (len == 0 || bit >= 32)
							REG(rn) = 0;
						else
							REG(rn) = BIT(REG(rx), bit, std::min(len, 32));

						SET_FLAG_SZ(REG(rn));
						if (bit+len > 32)
						{
							m_core->astat |= SV;
						}
						break;
					}

					case 0x12:      /* FEXT Rx BY Ry (Sign Extended) */
					{
						int const bit = REG(ry) & 0x3f;
						int const len = (REG(ry) >> 6) & 0x3f;
						if (len == 0 || bit >= 32)
							REG(rn) = 0;
						else if (bit+len > 32)
							REG(rn) = UIREG(rx) >> bit;
						else
							REG(rn) = sext32(REG(rx) >> bit, std::min(len, 32));

						SET_FLAG_SZ(REG(rn));
						if (bit+len > 32)
						{
							m_core->astat |= SV;
						}
						break;
					}

					case 0x19:      /* Rn = Rn OR FDEP Rx BY Ry */
					{
						int const bit = REG(ry) & 0x3f;
						int const len = (REG(ry) >> 6) & 0x3f;

						if (len != 0 && bit < 32)
							REG(rn) |= (REG(rx) & make_bitmask32(std::min(len, 32))) << bit;

						SET_FLAG_SZ(REG(rn));
						if (bit+len > 32)
						{
							m_core->astat |= SV;
						}
						break;
					}

					case 0x30:      /* BSET Rx BY Ry */
					{
						UINT32 const shift = REG(ry);
						REG(rn) = REG(rx);
						if (shift < 32)
						{
							REG(rn) |= (1 << shift);
						}
						else
						{
							m_core->astat |= SV;
						}
						SET_FLAG_SZ(REG(rn));
						break;
					}

					case 0x31:      /* BCLR Rx BY Ry */
					{
						UINT32 const shift = REG(ry);
						REG(rn) = REG(rx);
						if (shift < 32)
						{
							REG(rn) &= ~(1 << shift);
						}
						else
						{
							m_core->astat |= SV;
						}
						SET_FLAG_SZ(REG(rn));
						break;
					}

					case 0x33:      /* BTST Rx BY Ry */
					{
						UINT32 const shift = REG(ry);
						if (shift < 32)
						{
							UINT32 const r = REG(rx) & (1 << shift);

							SET_FLAG_SZ(r);
						}
						else
						{
							m_core->astat |= SZ | SV;
						}
						break;
					}

					default:
						sharc_fatal("compute: shift operation %02X not implemented ! (%08X, %08X)", op >> 2, m_core->pc, opcode);
				}
				break;
			}

			default:
				sharc_fatal("compute: invalid single-function operation %02X", cu);
		}
	}
}

inline void PUSH_PC()
{
	if (m_core->pcstkp >= 30)
		sharc_fatal("PC Stack overflow!");

	if (m_core->pcstkp > 0)
		m_core->pcstack[m_core->pcstkp - 1] = m_core->pcstk;

	m_core->pcstkp++;

	m_core->stky &= ~PCEM;
	if (m_core->pcstkp >= 30)
		m_core->stky |= PCFL;
}

inline UINT32 POP_PC()
{
	if (m_core->pcstkp == 0)
		sharc_fatal("PC Stack underflow!");

	UINT32 const result = m_core->pcstk;

	m_core->pcstkp--;

	if (m_core->pcstkp < 30)
	{
		m_core->pcstack[m_core->pcstkp] = m_core->pcstk;
		if (m_core->pcstkp > 0)
		{
			m_core->pcstk = m_core->pcstack[m_core->pcstkp - 1];
		}
		else
		{
			m_core->pcstk = 0x00ffffff;
			m_core->stky |= PCEM;
		}
		m_core->stky &= ~PCFL;
	}

	return result;
}

inline UINT32 TOP_PC()
{
	return m_core->pcstk;
}

inline void PUSH_LOOP()
{
	if (m_core->lstkp >= 6)
		sharc_fatal("Loop Stack overflow!");

	if (m_core->lstkp > 0)
	{
		m_core->lcstack[m_core->lstkp - 1] = m_core->curlcntr;
		m_core->lastack[m_core->lstkp - 1] = m_core->laddr.pack();
	}
	m_core->curlcntr = m_core->lcntr;
	m_core->laddr.unpack(m_core->lastack[m_core->lstkp]);

	m_core->lstkp++;

	if (m_core->lstkp < 6)
		m_core->lcntr = m_core->lcstack[m_core->lstkp];
	else
		m_core->lcntr = 0xffffffff;

	m_core->stky &= ~LSEM;
}

inline void POP_LOOP()
{
	if (m_core->lstkp == 0)
		sharc_fatal("Loop Stack underflow!");

	m_core->lstkp--;

	m_core->lcntr = m_core->curlcntr;
	m_core->lastack[m_core->lstkp] = m_core->laddr.pack();

	if (m_core->lstkp > 0)
	{
		m_core->curlcntr = m_core->lcstack[m_core->lstkp - 1];
		m_core->laddr.unpack(m_core->lastack[m_core->lstkp - 1]);
	}
	else
	{
		m_core->curlcntr = 0xffffffff;
		m_core->laddr.unpack(0xffffffff);

		m_core->stky |= LSEM;
	}
}

inline void PUSH_STATUS_STACK()
{
	m_core->status_stkp++;
	if (m_core->status_stkp >= 5)
		sharc_fatal("Status stack overflow!");

	m_core->status_stack[m_core->status_stkp - 1].mode1 = GET_UREG(REG_MODE1);
	m_core->status_stack[m_core->status_stkp - 1].astat = GET_UREG(REG_ASTAT);

	m_core->stky &= ~SSEM;
}

inline void POP_STATUS_STACK()
{
	if (m_core->status_stkp <= 0)
		sharc_fatal("Status stack underflow!");

	m_core->status_stkp--;

	UINT32 const flags_mask = FLG0 | FLG1 | FLG2 | FLG3;
	SET_UREG(REG_MODE1, m_core->status_stack[m_core->status_stkp].mode1);
	SET_UREG(REG_ASTAT, (m_core->astat & flags_mask) | (m_core->status_stack[m_core->status_stkp].astat & ~flags_mask));

	if (m_core->status_stkp == 0)
		m_core->stky |= SSEM;
}

inline int IF_CONDITION_CODE(int cond)
{
	switch (cond)
	{
		case 0x00:  return m_core->astat & AZ;        /* EQ */
		case 0x01:  return SHARC_COND_LT;             /* LT */
		case 0x02:  return SHARC_COND_LE;             /* LE */
		case 0x03:  return (m_core->astat & AC);      /* AC */
		case 0x04:  return (m_core->astat & AV);      /* AV */
		case 0x05:  return (m_core->astat & MV);      /* MV */
		case 0x06:  return (m_core->astat & MN);      /* MS */
		case 0x07:  return (m_core->astat & SV);      /* SV */
		case 0x08:  return (m_core->astat & SZ);      /* SZ */
		case 0x09:  return (m_core->flag[0] != 0);    /* FLAG0 */
		case 0x0a:  return (m_core->flag[1] != 0);    /* FLAG1 */
		case 0x0b:  return (m_core->flag[2] != 0);    /* FLAG2 */
		case 0x0c:  return (m_core->flag[3] != 0);    /* FLAG3 */
		case 0x0d:  return (m_core->astat & BTF);     /* TF */
		case 0x0e:  return 0;                         /* BM */
		case 0x0f:  return (m_core->curlcntr != 1);   /* NOT LCE */
		case 0x10:  return !(m_core->astat & AZ);     /* NOT EQUAL */
		case 0x11:  return !SHARC_COND_LT;            /* GE */
		case 0x12:  return !SHARC_COND_LE;            /* GT */
		case 0x13:  return !(m_core->astat & AC);     /* NOT AC */
		case 0x14:  return !(m_core->astat & AV);     /* NOT AV */
		case 0x15:  return !(m_core->astat & MV);     /* NOT MV */
		case 0x16:  return !(m_core->astat & MN);     /* NOT MS */
		case 0x17:  return !(m_core->astat & SV);     /* NOT SV */
		case 0x18:  return !(m_core->astat & SZ);     /* NOT SZ */
		case 0x19:  return (m_core->flag[0] == 0);    /* NOT FLAG0 */
		case 0x1a:  return (m_core->flag[1] == 0);    /* NOT FLAG1 */
		case 0x1b:  return (m_core->flag[2] == 0);    /* NOT FLAG2 */
		case 0x1c:  return (m_core->flag[3] == 0);    /* NOT FLAG3 */
		case 0x1d:  return !(m_core->astat & BTF);    /* NOT TF */
		case 0x1e:  return 1;                         /* NOT BM */
		case 0x1f:  return 1;                         /* TRUE */
	}
	return 1;
}

inline int DO_CONDITION_CODE(int cond)
{
	switch (cond)
	{
		case 0x00:  return m_core->astat & AZ;        /* EQ */
		case 0x01:  return SHARC_COND_LT;             /* LT */
		case 0x02:  return SHARC_COND_LE;             /* LE */
		case 0x03:  return (m_core->astat & AC);      /* AC */
		case 0x04:  return (m_core->astat & AV);      /* AV */
		case 0x05:  return (m_core->astat & MV);      /* MV */
		case 0x06:  return (m_core->astat & MN);      /* MS */
		case 0x07:  return (m_core->astat & SV);      /* SV */
		case 0x08:  return (m_core->astat & SZ);      /* SZ */
		case 0x09:  return (m_core->flag[0] != 0);    /* FLAG0 */
		case 0x0a:  return (m_core->flag[1] != 0);    /* FLAG1 */
		case 0x0b:  return (m_core->flag[2] != 0);    /* FLAG2 */
		case 0x0c:  return (m_core->flag[3] != 0);    /* FLAG3 */
		case 0x0d:  return (m_core->astat & BTF);     /* TF */
		case 0x0e:  return 0;                         /* BM */
		case 0x0f:  return (m_core->curlcntr == 1);   /* LCE */
		case 0x10:  return !(m_core->astat & AZ);     /* NOT EQUAL */
		case 0x11:  return !SHARC_COND_LT;            /* GE */
		case 0x12:  return !SHARC_COND_LE;            /* GT */
		case 0x13:  return !(m_core->astat & AC);     /* NOT AC */
		case 0x14:  return !(m_core->astat & AV);     /* NOT AV */
		case 0x15:  return !(m_core->astat & MV);     /* NOT MV */
		case 0x16:  return !(m_core->astat & MN);     /* NOT MS */
		case 0x17:  return !(m_core->astat & SV);     /* NOT SV */
		case 0x18:  return !(m_core->astat & SZ);     /* NOT SZ */
		case 0x19:  return (m_core->flag[0] == 0);    /* NOT FLAG0 */
		case 0x1a:  return (m_core->flag[1] == 0);    /* NOT FLAG1 */
		case 0x1b:  return (m_core->flag[2] == 0);    /* NOT FLAG2 */
		case 0x1c:  return (m_core->flag[3] == 0);    /* NOT FLAG3 */
		case 0x1d:  return !(m_core->astat & BTF);    /* NOT TF */
		case 0x1e:  return 1;                         /* NOT BM */
		case 0x1f:  return 0;                         /* FALSE (FOREVER) */
	}
	return 1;
}

/*****************************************************************************/
/* | 001xxxxxx | */

/* compute / dreg <-> DM / dreg <-> PM */
static void sharcop_compute_dreg_dm_dreg_pm()
{
	int const pm_dreg = (m_core->opcode >> 23) & 0xf;
	int const pmm = op_get_pmm(m_core->opcode);
	int const pmi = op_get_pmi(m_core->opcode);
	int const dm_dreg = (m_core->opcode >> 33) & 0xf;
	int const dmm = op_get_dmm(m_core->opcode);
	int const dmi = op_get_dmi(m_core->opcode);
	int const pmd = (m_core->opcode >> 37) & 0x1;
	int const dmd = (m_core->opcode >> 44) & 0x1;
	int const compute = op_get_compute(m_core->opcode);

	/* due to parallelity issues, source DREGs must be saved */
	/* because the compute operation may change them */
	UINT32 const parallel_pm_dreg = REG(pm_dreg);
	UINT32 const parallel_dm_dreg = REG(dm_dreg);

	if (compute)
		COMPUTE(compute);

	if (pmd)        // dreg -> PM
	{
		pm_write32(PM_REG_I(pmi), parallel_pm_dreg);
		PM_REG_I(pmi) += PM_REG_M(pmm);
		UPDATE_CIRCULAR_BUFFER_PM(pmi);
	}
	else            // PM -> dreg
	{
		REG(pm_dreg) = pm_read32(PM_REG_I(pmi));
		PM_REG_I(pmi) += PM_REG_M(pmm);
		UPDATE_CIRCULAR_BUFFER_PM(pmi);
	}

	if (dmd)        // dreg -> DM
	{
		dm_write32(DM_REG_I(dmi), parallel_dm_dreg);
		DM_REG_I(dmi) += DM_REG_M(dmm);
		UPDATE_CIRCULAR_BUFFER_DM(dmi);
	}
	else            // DM -> dreg
	{
		REG(dm_dreg) = dm_read32(DM_REG_I(dmi));
		DM_REG_I(dmi) += DM_REG_M(dmm);
		UPDATE_CIRCULAR_BUFFER_DM(dmi);
	}
}

/*****************************************************************************/
/* | 00000001x | */

/* compute */
static void sharcop_compute()
{
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond) && compute)
		COMPUTE(compute);
}

/*****************************************************************************/
/* | 010xxxxxx | */

/* compute / ureg <-> DM|PM, pre-modify */
static void sharcop_compute_ureg_dmpm_premod()
{
	int const i = (m_core->opcode >> 41) & 0x7;
	int const m = (m_core->opcode >> 38) & 0x7;
	int const cond = op_get_cond(m_core->opcode);
	int const g = (m_core->opcode >> 32) & 0x1;
	int const d = (m_core->opcode >> 31) & 0x1;
	int const ureg = (m_core->opcode >> 23) & 0xff;
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond))
	{
		/* due to parallelity issues, source UREG must be saved */
		/* because the compute operation may change it */
		UINT32 const parallel_ureg = GET_UREG(ureg);

		if (compute)
			COMPUTE(compute);

		if (g)      /* PM */
		{
			if (d)      /* ureg -> PM */
			{
				if (ureg == 0xdb)       /* PX register access is always 48-bit */
					pm_write48(PM_REG_I(i)+PM_REG_M(m), m_core->px);
				else
					pm_write32(PM_REG_I(i)+PM_REG_M(m), parallel_ureg);
			}
			else        /* PM <- ureg */
			{
				if (ureg == 0xdb)       /* PX register access is always 48-bit */
					m_core->px = pm_read48(PM_REG_I(i)+PM_REG_M(m));
				else
					SET_UREG(ureg, pm_read32(PM_REG_I(i)+PM_REG_M(m)));
			}
		}
		else    /* DM */
		{
			if (d)      /* ureg -> DM */
				dm_write32(DM_REG_I(i)+DM_REG_M(m), parallel_ureg);
			else        /* DM <- ureg */
				SET_UREG(ureg, dm_read32(DM_REG_I(i)+DM_REG_M(m)));
		}
	}
}

/* compute / ureg <-> DM|PM, post-modify */
static void sharcop_compute_ureg_dmpm_postmod()
{
	int const i = (m_core->opcode >> 41) & 0x7;
	int const m = (m_core->opcode >> 38) & 0x7;
	int const cond = op_get_cond(m_core->opcode);
	int const g = (m_core->opcode >> 32) & 0x1;
	int const d = (m_core->opcode >> 31) & 0x1;
	int const ureg = (m_core->opcode >> 23) & 0xff;
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond))
	{
		/* due to parallelity issues, source UREG must be saved */
		/* because the compute operation may change it */
		UINT32 const parallel_ureg = GET_UREG(ureg);

		if (compute)
			COMPUTE(compute);

		if (g)      /* PM */
		{
			if (d)      /* ureg -> PM */
			{
				if (ureg == 0xdb)       /* PX register access is always 48-bit */
					pm_write48(PM_REG_I(i), m_core->px);
				else
					pm_write32(PM_REG_I(i), parallel_ureg);
				PM_REG_I(i) += PM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_PM(i);
			}
			else        /* PM <- ureg */
			{
				if (ureg == 0xdb)       /* PX register access is always 48-bit */
					m_core->px = pm_read48(PM_REG_I(i));
				else
					SET_UREG(ureg, pm_read32(PM_REG_I(i)));
				PM_REG_I(i) += PM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_PM(i);
			}
		}
		else    /* DM */
		{
			if (d)      /* ureg -> DM */
			{
				dm_write32(DM_REG_I(i), parallel_ureg);
				DM_REG_I(i) += DM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_DM(i);
			}
			else        /* DM <- ureg */
			{
				SET_UREG(ureg, dm_read32(DM_REG_I(i)));
				DM_REG_I(i) += DM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_DM(i);
			}
		}
	}
}

/*****************************************************************************/
/* | 0110xxxxx | */

/* compute / dreg <- DM, immediate modify */
static void sharcop_compute_dm_to_dreg_immmod()
{
	int const cond = op_get_cond(m_core->opcode);
	int const u = (m_core->opcode >> 38) & 0x1;
	int const dreg = (m_core->opcode >> 23) & 0xf;
	int const i = (m_core->opcode >> 41) & 0x7;
	int const mod = op_get_reladdr(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond))
	{
		if (compute)
		{
			COMPUTE(compute);
		}

		if (u)      /* post-modify with update */
		{
			REG(dreg) = dm_read32(DM_REG_I(i));
			DM_REG_I(i) += mod;
			UPDATE_CIRCULAR_BUFFER_DM(i);
		}
		else        /* pre-modify, no update */
		{
			REG(dreg) = dm_read32(DM_REG_I(i) + mod);
		}
	}
}

/* compute / dreg -> DM, immediate modify */
static void sharcop_compute_dreg_to_dm_immmod()
{
	int const cond = op_get_cond(m_core->opcode);
	int const u = (m_core->opcode >> 38) & 0x1;
	int const dreg = (m_core->opcode >> 23) & 0xf;
	int const i = (m_core->opcode >> 41) & 0x7;
	int const mod = op_get_reladdr(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	/* due to parallelity issues, source REG must be saved */
	/* because the shift operation may change it */
	UINT32 const parallel_dreg = REG(dreg);

	if (IF_CONDITION_CODE(cond))
	{
		if (compute)
			COMPUTE(compute);

		if (u)      /* post-modify with update */
		{
			dm_write32(DM_REG_I(i), parallel_dreg);
			DM_REG_I(i) += mod;
			UPDATE_CIRCULAR_BUFFER_DM(i);
		}
		else        /* pre-modify, no update */
		{
			dm_write32(DM_REG_I(i) + mod, parallel_dreg);
		}
	}
}

/* compute / dreg <- PM, immediate modify */
static void sharcop_compute_pm_to_dreg_immmod()
{
	int const cond = op_get_cond(m_core->opcode);
	int const u = (m_core->opcode >> 38) & 0x1;
	int const dreg = (m_core->opcode >> 23) & 0xf;
	int const i = (m_core->opcode >> 41) & 0x7;
	int const mod = op_get_reladdr(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond))
	{
		if (compute)
			COMPUTE(compute);

		if (u)      /* post-modify with update */
		{
			REG(dreg) = pm_read32(PM_REG_I(i));
			PM_REG_I(i) += mod;
			UPDATE_CIRCULAR_BUFFER_PM(i);
		}
		else        /* pre-modify, no update */
		{
			REG(dreg) = pm_read32(PM_REG_I(i) + mod);
		}
	}
}

/* compute / dreg -> PM, immediate modify */
static void sharcop_compute_dreg_to_pm_immmod()
{
	int const cond = op_get_cond(m_core->opcode);
	int const u = (m_core->opcode >> 38) & 0x1;
	int const dreg = (m_core->opcode >> 23) & 0xf;
	int const i = (m_core->opcode >> 41) & 0x7;
	int const mod = op_get_reladdr(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	/* due to parallelity issues, source REG must be saved */
	/* because the compute operation may change it */
	UINT32 const parallel_dreg = REG(dreg);

	if (IF_CONDITION_CODE(cond))
	{
		if (compute)
			COMPUTE(compute);

		if (u)      /* post-modify with update */
		{
			pm_write32(PM_REG_I(i), parallel_dreg);
			PM_REG_I(i) += mod;
			UPDATE_CIRCULAR_BUFFER_PM(i);
		}
		else        /* pre-modify, no update */
		{
			pm_write32(PM_REG_I(i) + mod, parallel_dreg);
		}
	}
}

/*****************************************************************************/
/* | 0111xxxxx | */

/* compute / ureg <-> ureg */
static void sharcop_compute_ureg_to_ureg()
{
	int const src_ureg = op_get_ureg_src(m_core->opcode);
	int const dst_ureg = op_get_ureg_dst(m_core->opcode);
	int const cond = op_get_cond_ureg(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (IF_CONDITION_CODE(cond))
	{
		/* due to parallelity issues, source UREG must be saved */
		/* because the compute operation may change it */
		UINT32 const parallel_ureg = GET_UREG(src_ureg);

		if (compute)
			COMPUTE(compute);

		SET_UREG(dst_ureg, parallel_ureg);
	}
}

/*****************************************************************************/
/* | 1000xxxxx | */

/* immediate shift / dreg <-> DM|PM */
static void sharcop_imm_shift_dreg_dmpm()
{
	int const i = (m_core->opcode >> 41) & 0x7;
	int const m = (m_core->opcode >> 38) & 0x7;
	int const g = (m_core->opcode >> 32) & 0x1;
	int const d = (m_core->opcode >> 31) & 0x1;
	int const dreg = (m_core->opcode >> 23) & 0xf;
	int const cond = op_get_cond(m_core->opcode);
	int const data = ((m_core->opcode >> 8) & 0xff) | ((m_core->opcode >> 19) & 0xf00);
	int const shiftop = (m_core->opcode >> 16) & 0x3f;
	int const rn = (m_core->opcode >> 4) & 0xf;
	int const rx = (m_core->opcode & 0xf);

	if (IF_CONDITION_CODE(cond))
	{
		/* due to parallelity issues, source REG must be saved */
		/* because the shift operation may change it */
		UINT32 const parallel_dreg = REG(dreg);

		SHIFT_OPERATION_IMM(shiftop, data, rn, rx);

		if (g)      /* PM */
		{
			if (d)      /* dreg -> PM */
			{
				pm_write32(PM_REG_I(i), parallel_dreg);
				PM_REG_I(i) += PM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_PM(i);
			}
			else        /* PM <- dreg */
			{
				REG(dreg) = pm_read32(PM_REG_I(i));
				PM_REG_I(i) += PM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_PM(i);
			}
		}
		else        /* DM */
		{
			if (d)      /* dreg -> DM */
			{
				dm_write32(DM_REG_I(i), parallel_dreg);
				DM_REG_I(i) += DM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_DM(i);
			}
			else    /* DM <- dreg */
			{
				REG(dreg) = dm_read32(DM_REG_I(i));
				DM_REG_I(i) += DM_REG_M(m);
				UPDATE_CIRCULAR_BUFFER_DM(i);
			}
		}
	}
}

/*****************************************************************************/
/* | 00000010x | */

/* immediate shift */
static void sharcop_imm_shift()
{
	int const cond = op_get_cond(m_core->opcode);
	int const data = ((m_core->opcode >> 8) & 0xff) | ((m_core->opcode >> 19) & 0xf00);
	int const shiftop = (m_core->opcode >> 16) & 0x3f;
	int const rn = (m_core->opcode >> 4) & 0xf;
	int const rx = (m_core->opcode & 0xf);

	if (IF_CONDITION_CODE(cond))
		SHIFT_OPERATION_IMM(shiftop, data, rn, rx);
}

/*****************************************************************************/
/* | 00000100x | */

/* compute / modify */
static void sharcop_compute_modify()
{
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);
	int const g = (m_core->opcode >> 38) & 0x1;
	int const m = (m_core->opcode >> 27) & 0x7;
	int const i = (m_core->opcode >> 30) & 0x7;

	if (IF_CONDITION_CODE(cond))
	{
		if (compute)
			COMPUTE(compute);

		if (g)      /* Modify PM */
		{
			PM_REG_I(i) += PM_REG_M(m);
			UPDATE_CIRCULAR_BUFFER_PM(i);
		}
		else        /* Modify DM */
		{
			DM_REG_I(i) += DM_REG_M(m);
			UPDATE_CIRCULAR_BUFFER_DM(i);
		}
	}
}

/*****************************************************************************/
/* | 00000110x | */

/* direct call to absolute address */
static void sharcop_direct_call()
{
	int const j = op_get_jump_j(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	UINT32 const address = m_core->opcode & 0xffffff;

	if (IF_CONDITION_CODE(cond))
	{
		PUSH_PC();
		if (j)
		{
			//m_core->pcstk = m_core->pc + 3;     /* 1 instruction + 2 delayed instructions */
			m_core->pcstk = m_core->nfaddr;     /* 1 instruction + 2 delayed instructions */
			CHANGE_PC_DELAYED(address);
		}
		else
		{
			//m_core->pcstk = m_core->pc + 1;
			m_core->pcstk = m_core->daddr;
			CHANGE_PC(address);
		}
	}
}

/* direct jump to absolute address */
static void sharcop_direct_jump()
{
	int const la = op_get_jump_la(m_core->opcode);
	int const ci = op_get_jump_ci(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	UINT32 const address = m_core->opcode & 0xffffff;

	if (IF_CONDITION_CODE(cond))
	{
		// Clear Interrupt
		if (ci)
		{
			// TODO: timer and VIRPT interrupts also push the status stack
			if (m_core->active_irq_num >= 6 && m_core->active_irq_num <= 8)
				POP_STATUS_STACK();

			m_core->interrupt_active = 0;
			m_core->irptl &= ~(1 << m_core->active_irq_num);
		}

		if (la)
		{
			POP_PC();
			POP_LOOP();
		}

		if (j)
			CHANGE_PC_DELAYED(address);
		else
			CHANGE_PC(address);
	}
}

/*****************************************************************************/
/* | 00000111x | */

/* direct call to relative address */
static void sharcop_relative_call()
{
	int const j = op_get_jump_j(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	UINT32 const address = m_core->opcode & 0xffffff;

	if (IF_CONDITION_CODE(cond))
	{
		PUSH_PC();
		if (j)
		{
			m_core->pcstk = m_core->pc + 3;  /* 1 instruction + 2 delayed instructions */
			CHANGE_PC_DELAYED(m_core->pc + sext32(address, 24));
		}
		else
		{
			m_core->pcstk = m_core->pc + 1;
			CHANGE_PC(m_core->pc + sext32(address, 24));
		}
	}
}

/* direct jump to relative address */
static void sharcop_relative_jump()
{
	int const la = op_get_jump_la(m_core->opcode);
	int const ci = op_get_jump_ci(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	UINT32 const address = m_core->opcode & 0xffffff;

	if (IF_CONDITION_CODE(cond))
	{
		// Clear Interrupt
		if (ci)
		{
			// TODO: timer and VIRPT interrupts also push the status stack
			if (m_core->active_irq_num >= 6 && m_core->active_irq_num <= 8)
				POP_STATUS_STACK();

			m_core->interrupt_active = 0;
			m_core->irptl &= ~(1 << m_core->active_irq_num);
		}

		if (la)
		{
			POP_PC();
			POP_LOOP();
		}

		if (j)
			CHANGE_PC_DELAYED(m_core->pc + sext32(address, 24));
		else
			CHANGE_PC(m_core->pc + sext32(address, 24));
	}
}

/*****************************************************************************/
/* | 00001000x | */

/* indirect jump */
static void sharcop_indirect_jump()
{
	int const la = op_get_jump_la(m_core->opcode);
	int const ci = op_get_jump_ci(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	int const pmi = op_get_pmi(m_core->opcode);
	int const pmm = op_get_pmm(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	// Clear Interrupt
	if (ci)
	{
		// TODO: timer and VIRPT interrupts also push the status stack
		if (m_core->active_irq_num >= 6 && m_core->active_irq_num <= 8)
			POP_STATUS_STACK();

		m_core->interrupt_active = 0;
		m_core->irptl &= ~(1 << m_core->active_irq_num);
	}

	if (e)      /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (la)
			{
				POP_PC();
				POP_LOOP();
			}

			if (j)
				CHANGE_PC_DELAYED(PM_REG_I(pmi) + PM_REG_M(pmm));
			else
				CHANGE_PC(PM_REG_I(pmi) + PM_REG_M(pmm));
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			if (la)
			{
				POP_PC();
				POP_LOOP();
			}

			if (j)
				CHANGE_PC_DELAYED(PM_REG_I(pmi) + PM_REG_M(pmm));
			else
				CHANGE_PC(PM_REG_I(pmi) + PM_REG_M(pmm));
		}
	}
}

/* indirect call */
static void sharcop_indirect_call()
{
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	int const pmi = op_get_pmi(m_core->opcode);
	int const pmm = op_get_pmm(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (e)      /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			PUSH_PC();
			if (j)
			{
				//m_core->pcstk = m_core->pc + 3;     /* 1 instruction + 2 delayed instructions */
				m_core->pcstk = m_core->nfaddr;     /* 1 instruction + 2 delayed instructions */
				CHANGE_PC_DELAYED(PM_REG_I(pmi) + PM_REG_M(pmm));
			}
			else
			{
				//m_core->pcstk = m_core->pc + 1;
				m_core->pcstk = m_core->daddr;
				CHANGE_PC(PM_REG_I(pmi) + PM_REG_M(pmm));
			}
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			PUSH_PC();
			if (j)
			{
				//m_core->pcstk = m_core->pc + 3;     /* 1 instruction + 2 delayed instructions */
				m_core->pcstk = m_core->nfaddr;     /* 1 instruction + 2 delayed instructions */
				CHANGE_PC_DELAYED(PM_REG_I(pmi) + PM_REG_M(pmm));
			}
			else
			{
				//m_core->pcstk = m_core->pc + 1;
				m_core->pcstk = m_core->daddr;
				CHANGE_PC(PM_REG_I(pmi) + PM_REG_M(pmm));
			}
		}
	}
}

/*****************************************************************************/
/* | 00001001x | */

/* indirect jump to relative address */
static void sharcop_relative_jump_compute()
{
	int const la = op_get_jump_la(m_core->opcode);
	int const ci = op_get_jump_ci(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	// Clear Interrupt
	if (ci)
	{
		// TODO: timer and VIRPT interrupts also push the status stack
		if (m_core->active_irq_num >= 6 && m_core->active_irq_num <= 8)
			POP_STATUS_STACK();

		m_core->interrupt_active = 0;
		m_core->irptl &= ~(1 << m_core->active_irq_num);
	}

	if (e)      /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (la)
			{
				POP_PC();
				POP_LOOP();
			}

			if (j)
				CHANGE_PC_DELAYED(m_core->pc + op_get_reladdr(m_core->opcode));
			else
				CHANGE_PC(m_core->pc + op_get_reladdr(m_core->opcode));
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			if (la)
			{
				POP_PC();
				POP_LOOP();
			}

			if (j)
				CHANGE_PC_DELAYED(m_core->pc + op_get_reladdr(m_core->opcode));
			else
				CHANGE_PC(m_core->pc + op_get_reladdr(m_core->opcode));
		}
	}
}

/* indirect call to relative address */
static void sharcop_relative_call_compute()
{
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	if (e)      /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			PUSH_PC();
			if (j)
			{
				//m_core->pcstk = m_core->pc + 3;     /* 1 instruction + 2 delayed instructions */
				m_core->pcstk = m_core->nfaddr;     /* 1 instruction + 2 delayed instructions */
				CHANGE_PC_DELAYED(m_core->pc + op_get_reladdr(m_core->opcode));
			}
			else
			{
				//m_core->pcstk = m_core->pc + 1;
				m_core->pcstk = m_core->daddr;
				CHANGE_PC(m_core->pc + op_get_reladdr(m_core->opcode));
			}
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			PUSH_PC();
			if (j)
			{
				//m_core->pcstk = m_core->pc + 3;     /* 1 instruction + 2 delayed instructions */
				m_core->pcstk = m_core->nfaddr;     /* 1 instruction + 2 delayed instructions */
				CHANGE_PC_DELAYED(m_core->pc + op_get_reladdr(m_core->opcode));
			}
			else
			{
				//m_core->pcstk = m_core->pc + 1;
				m_core->pcstk = m_core->daddr;
				CHANGE_PC(m_core->pc + op_get_reladdr(m_core->opcode));
			}
		}
	}
}

/*****************************************************************************/
/* | 110xxxxxx | */

/* indirect jump / compute / dreg <-> DM */
static void sharcop_indirect_jump_compute_dreg_dm()
{
	int const d = (m_core->opcode >> 44) & 0x1;
	int const dmi = op_get_dmi(m_core->opcode);
	int const dmm = op_get_dmm(m_core->opcode);
	int const pmi = op_get_pmi(m_core->opcode);
	int const pmm = op_get_pmm(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const dreg = (m_core->opcode >> 23) & 0xf;

	if (IF_CONDITION_CODE(cond))
	{
		CHANGE_PC(PM_REG_I(pmi) + PM_REG_M(pmm));
	}
	else
	{
		UINT32 const compute = op_get_compute(m_core->opcode);
		/* due to parallelity issues, source REG must be saved */
		/* because the compute operation may change it */
		UINT32 const parallel_dreg = REG(dreg);

		if (compute)
			COMPUTE(compute);

		if (d)      /* dreg -> DM */
		{
			dm_write32(DM_REG_I(dmi), parallel_dreg);
			DM_REG_I(dmi) += DM_REG_M(dmm);
			UPDATE_CIRCULAR_BUFFER_DM(dmi);
		}
		else        /* DM <- dreg */
		{
			REG(dreg) = dm_read32(DM_REG_I(dmi));
			DM_REG_I(dmi) += DM_REG_M(dmm);
			UPDATE_CIRCULAR_BUFFER_DM(dmi);
		}
	}
}

/*****************************************************************************/
/* | 111xxxxxx | */

/* relative jump / compute / dreg <-> DM */
static void sharcop_relative_jump_compute_dreg_dm()
{
	int const d = (m_core->opcode >> 44) & 0x1;
	int const dmi = op_get_dmi(m_core->opcode);
	int const dmm = op_get_dmm(m_core->opcode);
	int const cond = op_get_cond(m_core->opcode);
	int const dreg = (m_core->opcode >> 23) & 0xf;

	if (IF_CONDITION_CODE(cond))
	{
		CHANGE_PC(m_core->pc + op_get_reladdr(m_core->opcode));
	}
	else
	{
		UINT32 const compute = op_get_compute(m_core->opcode);
		/* due to parallelity issues, source REG must be saved */
		/* because the compute operation may change it */
		UINT32 const parallel_dreg = REG(dreg);

		if (compute)
			COMPUTE(compute);

		if (d)      /* dreg -> DM */
		{
			dm_write32(DM_REG_I(dmi), parallel_dreg);
			DM_REG_I(dmi) += DM_REG_M(dmm);
			UPDATE_CIRCULAR_BUFFER_DM(dmi);
		}
		else        /* DM <- dreg */
		{
			REG(dreg) = dm_read32(DM_REG_I(dmi));
			DM_REG_I(dmi) += DM_REG_M(dmm);
			UPDATE_CIRCULAR_BUFFER_DM(dmi);
		}
	}
}

/*****************************************************************************/
/* | 00001010x | */

/* return from subroutine / compute */
static void sharcop_rts()
{
	int const cond = op_get_cond(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	//int const lr = (m_core->opcode >> 24) & 0x1;
	int const compute = op_get_compute(m_core->opcode);

	//if(lr)
	//  sharc_fatal("rts: loop reentry not implemented!");

	if (e)      /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (j)
				CHANGE_PC_DELAYED(POP_PC());
			else
				CHANGE_PC(POP_PC());
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			if (j)
				CHANGE_PC_DELAYED(POP_PC());
			else
				CHANGE_PC(POP_PC());
		}
	}
}

/*****************************************************************************/
/* | 00001011x | */

/* return from interrupt / compute */
static void sharcop_rti()
{
	int const cond = op_get_cond(m_core->opcode);
	int const j = op_get_jump_j(m_core->opcode);
	int const e = op_get_jump_e(m_core->opcode);
	int const compute = op_get_compute(m_core->opcode);

	m_core->irptl &= ~(1 << m_core->active_irq_num);

	if (e)       /* IF...ELSE */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (j)
				CHANGE_PC_DELAYED(POP_PC());
			else
				CHANGE_PC(POP_PC());
		}
		else
		{
			if (compute)
				COMPUTE(compute);
		}
	}
	else        /* IF */
	{
		if (IF_CONDITION_CODE(cond))
		{
			if (compute)
				COMPUTE(compute);

			if (j)
				CHANGE_PC_DELAYED(POP_PC());
			else
				CHANGE_PC(POP_PC());
		}
	}

	// TODO: timer and VIRPT interrupts also push the status stack
	if (m_core->active_irq_num >= 6 && m_core->active_irq_num <= 8)
		POP_STATUS_STACK();

	m_core->interrupt_active = 0;
	check_interrupts();
}

/*****************************************************************************/
/* | 00001100x | */

/* do until counter expired, LCNTR immediate */
static void sharcop_do_until_counter_imm()
{
	UINT16 const data = UINT16(m_core->opcode >> 24);
	int const offset = sext32(m_core->opcode & 0xffffff, 24);
	UINT32 const address = m_core->pc + offset;
	int const cond = 0xf;     /* until LCE (loop counter expired */
	int const distance = abs(offset);

	int type;
	if (distance == 1)
		type = 1;
	else if (distance == 2)
		type = 2;
	else
		type = 3;

	m_core->lcntr = data;
	PUSH_PC();
	PUSH_LOOP();
	m_core->pcstk = m_core->pc + 1;
	m_core->laddr.addr = address;
	m_core->laddr.code = cond;
	m_core->laddr.loop_type = type;
}

/*****************************************************************************/
/* | 00001101x | */

/* do until counter expired, LCNTR from UREG */
static void sharcop_do_until_counter_ureg()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	int const offset = sext32(m_core->opcode & 0xffffff, 24);
	UINT32 const address = m_core->pc + offset;
	int const cond = 0xf;     /* until LCE (loop counter expired */
	int const distance = abs(offset);

	int type;
	if (distance == 1)
		type = 1;
	else if (distance == 2)
		type = 2;
	else
		type = 3;

	m_core->lcntr = GET_UREG(ureg);
	PUSH_PC();
	PUSH_LOOP();
	m_core->pcstk = m_core->pc + 1;
	m_core->laddr.addr = address;
	m_core->laddr.code = cond;
	m_core->laddr.loop_type = type;
}

/*****************************************************************************/
/* | 00001110x | */

/* do until */
static void sharcop_do_until()
{
	int const cond = op_get_cond(m_core->opcode);
	int const offset = sext32(m_core->opcode & 0xffffff, 24);
	UINT32 const address = (m_core->pc + offset);

	PUSH_PC();
	PUSH_LOOP();
	m_core->pcstk = m_core->pc + 1;
	m_core->laddr.addr = address;
	m_core->laddr.code = cond;
	m_core->laddr.loop_type = 0;
}

/*****************************************************************************/
/* | 000100 | G | D | */

/* ureg <- DM (direct addressing) */
static void sharcop_dm_to_ureg_direct()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const address = UINT32(m_core->opcode);

	SET_UREG(ureg, dm_read32(address));
}

/* ureg -> DM (direct addressing) */
static void sharcop_ureg_to_dm_direct()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const address = UINT32(m_core->opcode);

	dm_write32(address, GET_UREG(ureg));
}

/* ureg <- PM (direct addressing) */
static void sharcop_pm_to_ureg_direct()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const address = UINT32(m_core->opcode);

	if (ureg == 0xdb)       // PX is 48-bit
		m_core->px = pm_read48(address);
	else
		SET_UREG(ureg, pm_read32(address));
}

/* ureg -> PM (direct addressing) */
static void sharcop_ureg_to_pm_direct()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const address = UINT32(m_core->opcode);

	if (ureg == 0xdb)       // PX is 48-bit
		pm_write48(address, m_core->px);
	else
		pm_write32(address, GET_UREG(ureg));
}

/*****************************************************************************/
/* | 101 | G | III | D | */

/* ureg <- DM (indirect addressing) */
static void sharcop_dm_to_ureg_indirect()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const offset = UINT32(m_core->opcode);
	int const i = (m_core->opcode >> 41) & 0x7;

	SET_UREG(ureg, dm_read32(DM_REG_I(i) + offset));
}

/* ureg -> DM (indirect addressing) */
static void sharcop_ureg_to_dm_indirect()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const offset = UINT32(m_core->opcode);
	int const i = (m_core->opcode >> 41) & 0x7;

	dm_write32(DM_REG_I(i) + offset, GET_UREG(ureg));
}

/* ureg <- PM (indirect addressing) */
static void sharcop_pm_to_ureg_indirect()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const offset = m_core->opcode & 0xffffff;
	int const i = (m_core->opcode >> 41) & 0x7;

	if (ureg == 0xdb)       /* PX is 48-bit */
		m_core->px = pm_read48(PM_REG_I(i) + offset);
	else
		SET_UREG(ureg, pm_read32(PM_REG_I(i) + offset));
}

/* ureg -> PM (indirect addressing) */
static void sharcop_ureg_to_pm_indirect()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const offset = UINT32(m_core->opcode);
	int const i = (m_core->opcode >> 41) & 0x7;

	if (ureg == 0xdb)       /* PX is 48-bit */
		pm_write48(PM_REG_I(i) + offset, m_core->px);
	else
		pm_write32(PM_REG_I(i) + offset, GET_UREG(ureg));
}

/*****************************************************************************/
/* | 1001xxxxx | */

/* immediate data -> DM|PM */
static void sharcop_imm_to_dmpm()
{
	int const i = (m_core->opcode >> 41) & 0x7;
	int const m = (m_core->opcode >> 38) & 0x7;
	int const g = (m_core->opcode >> 37) & 0x1;
	UINT32 data = UINT32(m_core->opcode);

	if (g)
	{
		/* program memory (PM) */
		pm_write32(PM_REG_I(i), data);
		PM_REG_I(i) += PM_REG_M(m);
		UPDATE_CIRCULAR_BUFFER_PM(i);
	}
	else
	{
		/* data memory (DM) */
		dm_write32(DM_REG_I(i), data);
		DM_REG_I(i) += DM_REG_M(m);
		UPDATE_CIRCULAR_BUFFER_DM(i);
	}
}

/*****************************************************************************/
/* | 00001111x | */

/* immediate data -> ureg */
static void sharcop_imm_to_ureg()
{
	int const ureg = (m_core->opcode >> 32) & 0xff;
	UINT32 const data = UINT32(m_core->opcode);

	SET_UREG(ureg, data);
}

/*****************************************************************************/
/* | 00010100x | */

/* system register bit manipulation */
static void sharcop_sysreg_bitop()
{
	int const bop = (m_core->opcode >> 37) & 0x7;
	int const sreg = (m_core->opcode >> 32) & 0xf;
	UINT32 const data = UINT32(m_core->opcode);

	UINT32 src = GET_UREG(0x70 | sreg);

	switch (bop)
	{
		case 0:     /* SET */
		{
			src |= data;
			break;
		}
		case 1:     /* CLEAR */
		{
			src &= ~data;
			break;
		}
		case 2:     /* TOGGLE */
		{
			src ^= data;
			break;
		}
		case 4:     /* TEST */
		{
			if ((src & data) == data)
				m_core->astat |= BTF;
			else
				m_core->astat &= ~BTF;
			break;
		}
		case 5:     /* XOR */
		{
			if (src == data)
				m_core->astat |= BTF;
			else
				m_core->astat &= ~BTF;
			break;
		}
		default:
			sharc_fatal("sysreg_bitop: invalid bitop %d", bop);
	}

	SET_UREG(0x70 | sreg, src);
}

/*****************************************************************************/
/* | 000101100 | */

/* I register modify */
static void sharcop_modify()
{
	int const g = (m_core->opcode >> 38) & 0x1;
	int const i = (m_core->opcode >> 32) & 0x7;
	INT32 const data = INT32(UINT32(m_core->opcode));

	if (g)      // PM
	{
		PM_REG_I(i) += data;
		UPDATE_CIRCULAR_BUFFER_PM(i);
	}
	else        // DM
	{
		DM_REG_I(i) += data;
		UPDATE_CIRCULAR_BUFFER_DM(i);
	}
}

/*****************************************************************************/
/* | 000101101 | */

/* I register bit-reverse */
static void sharcop_bit_reverse()
{
	sharc_fatal("sharcop_bit_reverse unimplemented");
}

/*****************************************************************************/
/* | 00010111x | */

/* push/pop stacks / flush cache */
static void sharcop_push_pop_stacks()
{
	if (m_core->opcode & 0x008000000000U)
	{
		PUSH_LOOP();
	}
	if (m_core->opcode & 0x004000000000U)
	{
		POP_LOOP();
	}
	if (m_core->opcode & 0x002000000000U)
	{
		PUSH_STATUS_STACK();
	}
	if (m_core->opcode & 0x001000000000U)
	{
		POP_STATUS_STACK();
	}
	if (m_core->opcode & 0x000800000000U)
	{
		// TODO: what should the top-of-stack value be after this?
		PUSH_PC();
	}
	if (m_core->opcode & 0x000400000000U)
	{
		POP_PC();
	}
}

/*****************************************************************************/
/* | 000000000 | */

static void sharcop_nop()
{
}

/*****************************************************************************/
/* | 000000001 | */

static void sharcop_idle()
{
	//CHANGE_PC(m_core->pc);

	m_core->daddr = m_core->pc;
	m_core->faddr = m_core->pc+1;
	m_core->nfaddr = m_core->pc+2;

	m_core->idle = 1;
}

/*****************************************************************************/

static void sharcop_unimplemented()
{
	sharc_fatal("Unimplemented opcode %012X at %08X: %s",
			(UINT32)m_core->opcode, m_core->pc, "");
}
