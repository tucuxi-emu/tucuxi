/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/dsp.h"

WII_TEST(dsp_csr_reports_arint)
{
   wii_dsp dsp;
   wii_dsp_init(&dsp);

   uint32_t value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, false, &value));
   WII_CHECK((value & WII_DSP_CSR_ARINT) != 0);
   WII_CHECK((value & WII_DSP_CSR_RESET) == 0);

   value = 0x08ACu | WII_DSP_CSR_RESET;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, false, &value));
   WII_CHECK((value & WII_DSP_CSR_RESET) == 0);
}

WII_TEST(dsp_status_and_word_access)
{
   wii_dsp dsp;
   wii_dsp_init(&dsp);

   uint32_t value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 4u, 2, false, &value));
   WII_CHECK((value & 0x8000u) == 0);

   value = 0x08ACu; /* assert HALT */
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   value = 0x08A8u; /* clear HALT */
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 4u, 2, false, &value));
   WII_CHECK((value & 0x8000u) != 0);

   value = 0x01000020u;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 0x20u, 4, true, &value));
   value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 0x20u, 4, false, &value));
   WII_CHECK_U32(value, 0x01000020u);
}
