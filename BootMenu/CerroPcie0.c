/** @file
  CerroPcie0Dxe.c - Qualcomm SM8650 PCIe0 RC + ECAM Bring-up DXE for Nubia Z60 Ultra (cerro).

  Ported from XiguaPcie0Dxe.c (SM8550) using verified SM8650 Linux 7.2 + sm8650-nubia-cerro.dts
  registers, clocks, RPMh rails, GPIOs, and SMMU SIDs.
  Brings up onboard WCN7851 (FastConnect 7800, PCI\VEN_17CB&DEV_1107) on PCIe0 to L0
  and configures hardware ECAM + Apps SMMU coherent identity so Windows 11 ARM64 native pci.sys
  + official Qualcomm qcwlanhmt8380.sys take over cleanly.
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiLib.h>

STATIC CHAR8 mCerroPcie0Diag[256] = "not-run";

#define PA_GCC                  0x00100000ULL
#define PA_PCIE0_PARF           0x01C00000ULL
#define PA_PCIE0_PHY            0x01C06000ULL
#define PA_TCSR_PCIE0_CLKREF    0x01FF1100ULL /* 0x01FC0000 + 0x31100 (tcsrcc-sm8650.c) */
#define PA_SPMI_CORE            0x0C400000ULL
#define PA_SPMI_CNFG            0x0C42D000ULL
#define PA_SPMI_OBSRVR          0x0C440000ULL
#define PA_SPMI_CHNLS           0x0C500000ULL
#define PA_TLMM                 0x0F100000ULL
#define PA_APPS_SMMU            0x15000000ULL
#define PA_GIC_ITS              0x17140000ULL
#define PA_APPS_RSC             0x17A20000ULL
#define PA_PCIE0_DBI            0x60000000ULL
#define PA_PCIE0_ELBI           0x60000F20ULL
#define PA_PCIE0_ATU            0x60001000ULL
#define PA_PCIE0_CFG            0x60100000ULL
#define PA_PCIE0_MEM            0x60300000ULL
#define SZ_PCIE0_MEM            0x03D00000ULL
#define PA_CMD_DB               0x81C60000ULL

/* Nubia Z60 Ultra (cerro) TLMM GPIOs (sm8650-nubia-cerro.dts + pwrseq-qcom-wcn.c) */
#define GPIO_WLAN_EN            16U
#define GPIO_BT_EN              17U
#define GPIO_SW_CTRL            18U
#define GPIO_WLAN_SW_CTRL       19U
#define GPIO_PCIE0_PERST        94U
#define GPIO_PCIE0_CLKREQ       95U
#define TLMM_GPIO_STRIDE        0x1000U

/* GCC PCIe0 offsets (gcc-sm8650.c) */
#define GCC_VOTE_0              0x52000U
#define GCC_VOTE_8              0x52008U
#define GCC_COLLAPSE            0x5214CU /* SM8650: pcie_0_gdsc BIT(0), pcie_0_phy_gdsc BIT(3) */
#define GCC_PCIE0_BCR           0x6B000U
#define GCC_PCIE0_GDSC          0x6B004U
#define GCC_PCIE0_RCHNG_RCG     0x6B058U
#define GCC_PCIE0_PIPE_MUX      0x6B070U
#define GCC_PCIE0_AUX_RCG       0x6B074U
#define GCC_PCIE0_PHY_GDSC      0x6C000U
#define GCC_PCIE0_PHY_BCR       0x6C01CU
#define GCC_VOTE8_BITS          0x7FU
#define GCC_VOTE0_BITS          ((1U << 12) | (1U << 19) | (1U << 22))

/* PARF 2.7.0 offsets (pcie-qcom.c cfg_1_9_0, shared SM8550/SM8650) */
#define PARF_SYS_CTRL           0x0000U
#define PARF_PM_CTRL            0x0020U
#define PARF_PHY_CTRL           0x0040U
#define PARF_MHI_CLK_RST        0x0174U
#define PARF_AXI_HALT           0x01A8U
#define PARF_LTSSM              0x01B0U
#define PARF_DBI_BASE           0x0350U
#define PARF_DBI_BASE_HI        0x0354U
#define PARF_SLV_SPACE          0x0358U
#define PARF_SLV_SPACE_HI       0x035CU
#define PARF_DEVICE_TYPE        0x1000U
#define PARF_SID_HASH_BASE      0x2000U
#define PARF_SID_BYPASS         0x2C00U

/* DesignWare DBI offsets */
#define DBI_COMMAND             0x0004U
#define DBI_BUS_NUMBERS         0x0018U
#define DBI_MEM_BASE_LIMIT      0x0020U
#define DBI_LINK_CTRL_STAT      0x0080U
#define DBI_MISC_CTRL_1         0x08BCU

/* QMP Gen3 x2 PHY tables (phy-qcom-qmp-pcie.c: sm8650-qmp-gen3x2-pcie-phy == sm8550_qmp_gen3x2_pciephy_cfg) */
#define WIFI_PHY_SW_RESET        0x0200U
#define WIFI_PHY_PCS_STATUS1     0x0214U
#define WIFI_PHY_POWER_DOWN_CTRL 0x0240U
#define WIFI_PHY_START_CTRL      0x0244U
#define WIFI_PHY_TX2_DELTA       (0x1600U - 0x0E00U)
#define WIFI_PHY_RX2_DELTA       (0x1800U - 0x1000U)

typedef struct {
  UINT16 Offset;
  UINT8  Value;
} PHY_REG_INIT;

STATIC CONST PHY_REG_INIT mPhySerdes[] = {
  {0x00c0, 0x01}, {0x00cc, 0x62}, {0x00d0, 0x02}, {0x0060, 0xf8}, {0x0064, 0x01}, {0x0000, 0x93},
  {0x0004, 0x01}, {0x00e0, 0x90}, {0x00e4, 0x82}, {0x00f4, 0x07}, {0x0070, 0x02}, {0x0010, 0x02},
  {0x0074, 0x16}, {0x0014, 0x16}, {0x0078, 0x36}, {0x0018, 0x36}, {0x0110, 0x08}, {0x00bc, 0x0a},
  {0x0120, 0x42}, {0x0080, 0x04}, {0x0084, 0x0d}, {0x0020, 0x0a}, {0x0024, 0x1a}, {0x0088, 0x41},
  {0x0028, 0x34}, {0x0090, 0xab}, {0x0094, 0xaa}, {0x0098, 0x01}, {0x0030, 0x55}, {0x0034, 0x55},
  {0x0038, 0x01}, {0x0140, 0x14}, {0x0164, 0x34}, {0x003c, 0x01}, {0x001c, 0x04}, {0x0174, 0x16},
  {0x01bc, 0x0f}, {0x0170, 0xa0},
};

STATIC CONST PHY_REG_INIT mPhyTx[] = {
  {0x0e84, 0x15}, {0x0e90, 0x3f}, {0x0ee4, 0x02}, {0x0e40, 0x06}, {0x0e3c, 0x18},
};

STATIC CONST PHY_REG_INIT mPhyRx[] = {
  {0x11a4, 0x38}, {0x10dc, 0x11}, {0x1160, 0xbf}, {0x1164, 0xbf}, {0x1168, 0xb7}, {0x116c, 0xea},
  {0x115c, 0x3f}, {0x1174, 0x5c}, {0x1178, 0x9c}, {0x117c, 0x1a}, {0x1180, 0x89}, {0x1170, 0xdc},
  {0x1188, 0x94}, {0x118c, 0x5b}, {0x1190, 0x1a}, {0x1194, 0x89}, {0x10cc, 0x00}, {0x1008, 0x09},
  {0x1014, 0x05}, {0x104c, 0x08}, {0x1050, 0x08}, {0x10d8, 0x0f}, {0x1118, 0x1c}, {0x10f8, 0x07},
  {0x11f8, 0x08},
};

STATIC CONST PHY_REG_INIT mPhyPcs[] = {
  {0x02dc, 0x05}, {0x0388, 0x77}, {0x0398, 0x0b}, {0x03e0, 0x0f}, {0x03d0, 0x8c},
};

STATIC CONST PHY_REG_INIT mPhyPcsMisc[] = {
  {0x06a4, 0x1e}, {0x06f4, 0x27}, {0x060c, 0x1d}, {0x0614, 0x07}, {0x0620, 0xc1}, {0x0694, 0x00},
};



extern VOID EFIAPI BootLog (IN CONST CHAR16 *Fmt, ...);

STATIC VOID
DiagAppend (CONST CHAR8 *Fmt, UINT32 A, UINT32 B, UINT32 C)
{
  UINTN Len = AsciiStrLen (mCerroPcie0Diag);
  if (Len + 4 < sizeof (mCerroPcie0Diag)) {
    AsciiSPrint (mCerroPcie0Diag + Len, sizeof (mCerroPcie0Diag) - Len, Fmt, A, B, C);
  }
}

STATIC VOID
StallMs (UINT32 Ms)
{
  gBS->Stall ((UINTN)Ms * 1000U);
}

STATIC VOID
TlmmCfg (UINT32 Pin, UINT32 Func, UINT32 Drv, UINT32 Pull, BOOLEAN Oe)
{
  UINT32 Val = (Pull & 3U) | ((Func & 0xFU) << 2) | ((Drv & 7U) << 6) | (Oe ? (1U << 9) : 0U);
  MmioWrite32 ((UINTN)(PA_TLMM + Pin * TLMM_GPIO_STRIDE), Val);
}

STATIC VOID
TlmmWrite (UINT32 Pin, BOOLEAN High)
{
  UINTN Reg = (UINTN)(PA_TLMM + Pin * TLMM_GPIO_STRIDE + 4U);
  UINT32 Val = MmioRead32 (Reg);
  if (High) { Val |= 2U; } else { Val &= ~2U; }
  MmioWrite32 (Reg, Val);
}

STATIC BOOLEAN
SpmiChnWr8 (UINT32 Apid, UINT8 Reg, UINT8 Val)
{
  UINTN Base = (UINTN)(PA_SPMI_CHNLS + Apid * 0x1000U);
  MmioWrite32 (Base + 0x10U, (UINT32)Val);
  MmioWrite32 (Base + 0x00U, ((UINT32)Reg << 4));
  for (UINT32 i = 0; i < 1000U; i++) {
    UINT32 St = MmioRead32 (Base + 0x08U);
    if (St & 1U) { return (St & 0xEU) == 0U; }
    gBS->Stall (2);
  }
  return FALSE;
}

STATIC UINT16 RdLe16 (CONST UINT8 *p) { return (UINT16)(p[0] | ((UINT16)p[1] << 8)); }
STATIC UINT32 RdLe32 (CONST UINT8 *p) { return (UINT32)RdLe16 (p) | ((UINT32)RdLe16 (p + 2) << 16); }

typedef struct {
  UINT32 Address;
  UINT16 Levels[16];
  UINT32 LevelCount;
} RPMH_RES;

STATIC BOOLEAN
CmdDbFind (CONST UINT8 *Db, UINTN Bytes, CONST CHAR8 *Name, RPMH_RES *Out)
{
  if (Bytes < 144 || RdLe32 (Db + 4) != 0x0c0330dbU) { return FALSE; }
  CHAR8 Id[8];
  ZeroMem (Id, sizeof (Id));
  for (UINTN i = 0; i < 8 && Name[i]; i++) { Id[i] = Name[i]; }
  for (UINTN s = 0; s < 8; s++) {
    CONST UINT8 *Slave = Db + 8 + 16 * s;
    if (!RdLe16 (Slave)) { break; }
    UINTN Heads = 144U + RdLe16 (Slave + 2);
    UINTN Data  = 144U + RdLe16 (Slave + 4);
    UINTN Count = RdLe16 (Slave + 6);
    if (Heads + Count * 24 > Bytes) { return FALSE; }
    for (UINTN e = 0; e < Count; e++) {
      CONST UINT8 *Entry = Db + Heads + 24 * e;
      if (CompareMem (Entry, Id, 8) != 0) { continue; }
      ZeroMem (Out, sizeof (*Out));
      Out->Address = RdLe32 (Entry + 16);
      UINTN Len = RdLe16 (Entry + 20);
      UINTN At  = Data + RdLe16 (Entry + 22);
      if (!Out->Address || At + Len > Bytes) { return FALSE; }
      for (UINTN l = 0; l + 1 < Len && Out->LevelCount < 16; l += 2) {
        UINT16 Lv = RdLe16 (Db + At + l);
        if (Out->LevelCount && !Lv) { break; }
        Out->Levels[Out->LevelCount++] = Lv;
      }
      return TRUE;
    }
  }
  return FALSE;
}

STATIC VOID
RpmhSendOne (UINT32 DrvMajor, UINT32 Addr, UINT32 Val)
{
  UINTN Base = (UINTN)(PA_APPS_RSC + 0x0D00U);
  UINT32 IrqClr = 0x08U;
  UINT32 Wait   = (DrvMajor >= 3U) ? 0x20U : 0x10U;
  UINT32 Ctrl   = (DrvMajor >= 3U) ? 0x24U : 0x14U;
  UINT32 CmdEn  = (DrvMajor >= 3U) ? 0x2CU : 0x1CU;
  UINT32 MsgId  = (DrvMajor >= 3U) ? 0x34U : 0x30U;
  UINT32 CAddr  = (DrvMajor >= 3U) ? 0x38U : 0x34U;
  UINT32 CData  = (DrvMajor >= 3U) ? 0x3CU : 0x38U;

  MmioWrite32 (Base + Ctrl, 0U);
  MmioWrite32 (Base + IrqClr, 1U);
  MmioWrite32 (Base + MsgId, 8U | (1U << 8) | (1U << 16));
  MmioWrite32 (Base + CAddr, Addr);
  MmioWrite32 (Base + CData, Val);
  MmioWrite32 (Base + Wait, 1U);
  MmioWrite32 (Base + CmdEn, 1U);
  MmioWrite32 (Base + Ctrl, 1U << 16);
  MmioWrite32 (Base + Ctrl, (1U << 16) | (1U << 24));
  StallMs (2);
  MmioWrite32 (Base + IrqClr, 1U);
  MmioWrite32 (Base + Ctrl, 0U);
  MmioWrite32 (Base + CmdEn, 0U);
}

STATIC VOID
EnableSleepClkAndRails (VOID)
{
  /* 1. PMK8550 GPIO3 32kHz sleep clock (SPMI v7 PPID 0x0BA) */
  UINT32 Ver = MmioRead32 ((UINTN)PA_SPMI_CORE);
  UINT32 Apids = MmioRead32 ((UINTN)(PA_SPMI_CORE + 0x04U)) & 0x7FFU;
  INT32 FoundApid = -1, Owner = -1;
  if ((Ver & 0xF0000000U) == 0x70000000U && Apids > 0U && Apids <= 1024U) {
    for (UINT32 i = 0; i < Apids; i++) {
      UINT32 m = MmioRead32 ((UINTN)(PA_SPMI_CORE + 0x2000U + 4U * i));
      if (!m || (((m >> 8) & 0xFFFU) != 0x0BAU)) { continue; }
      INT32 o = (INT32)(MmioRead32 ((UINTN)(PA_SPMI_CNFG + 4U * i)) & 7U);
      if (FoundApid < 0 || o == 0) { FoundApid = (INT32)i; Owner = o; }
    }
  }
  if (FoundApid >= 0 && Owner == 0) {
    SpmiChnWr8 ((UINT32)FoundApid, 0x40U, 0x01U); /* MODE_CTL: OUTPUT */
    SpmiChnWr8 ((UINT32)FoundApid, 0x41U, 0x00U); /* DIG_VIN_CTL */
    SpmiChnWr8 ((UINT32)FoundApid, 0x42U, 0x05U); /* DIG_PULL_CTL: NO_PULL */
    SpmiChnWr8 ((UINT32)FoundApid, 0x44U, 0x02U); /* DIG_OUT_SRC_CTL: func1 32.768kHz */
    SpmiChnWr8 ((UINT32)FoundApid, 0x45U, 0x03U); /* DIG_OUT_DRV_CTL: high drive */
    SpmiChnWr8 ((UINT32)FoundApid, 0x46U, 0x80U); /* EN_CTL: PERPH_EN */
  }

  /* 2. Copy AOP cmd-db and vote SM8650 cerro WCN7851 + PCIe0 PHY RPMh rails */
  UINT8 *CmdDb = AllocatePool (0x20000U);
  if (CmdDb == NULL) { return; }
  for (UINT32 Off = 0; Off < 0x20000U; Off += 4U) {
    UINT32 w = MmioRead32 ((UINTN)(PA_CMD_DB + Off));
    CmdDb[Off + 0] = (UINT8)(w & 0xFFU);
    CmdDb[Off + 1] = (UINT8)((w >> 8) & 0xFFU);
    CmdDb[Off + 2] = (UINT8)((w >> 16) & 0xFFU);
    CmdDb[Off + 3] = (UINT8)((w >> 24) & 0xFFU);
  }
  UINT32 DrvMajor = (MmioRead32 ((UINTN)PA_APPS_RSC) >> 16) & 0xFFU;
  MmioWrite32 ((UINTN)(PA_APPS_RSC + 0x0D00U), 7U);

  STATIC CONST struct { CONST CHAR8 *Name; UINT32 Mv; } Rails[] = {
    { "smpi4",  940U },  /* vdd-wlan (vreg_s4i_0p85) */
    { "ldob15", 1800U }, /* vddio (vreg_l15b_1p8) */
    { "ldoc3",  1200U }, /* vddio1p2 (vreg_l3c_1p2) */
    { "smpc2",  976U },  /* vddaon (vreg_s2c_0p8) */
    { "smpc3",  976U },  /* vdddig (vreg_s3c_0p9) */
    { "smpc1",  1316U }, /* vddrfa1p2 (vreg_s1c_1p2) */
    { "smpc6",  1856U }, /* vddrfa1p8 (vreg_s6c_1p8) */
    { "ldok6",  1800U }, /* vdd-wlan-ant-share (vreg_l6k_1p8) */
    { "ldoi1",  880U },  /* pcie0_phy vdda-phy (vreg_l1i_0p88) */
    { "ldoi3",  1200U }, /* pcie0_phy vdda-pll (vreg_l3i_1p2) */
  };
  UINT32 VotedMask = 0U;
  for (UINT32 i = 0; i < ARRAY_SIZE (Rails); i++) {
    RPMH_RES Res;
    if (!CmdDbFind (CmdDb, 0x20000U, Rails[i].Name, &Res)) { continue; }
    RpmhSendOne (DrvMajor, Res.Address + 8U, 7U);
    RpmhSendOne (DrvMajor, Res.Address,      Rails[i].Mv);
    RpmhSendOne (DrvMajor, Res.Address + 4U, 1U);
    VotedMask |= (1U << i);
  }

  /* Enable RPMH_RF_CLK1 ("clka1") for WCN7851 */
  RPMH_RES RfClk;
  BOOLEAN RfOk = FALSE;
  if (CmdDbFind (CmdDb, 0x20000U, "clka1", &RfClk)) {
    RpmhSendOne (DrvMajor, RfClk.Address + 4U, 1U);
    RfOk = TRUE;
  }

  /* Vote SM8650 PCIe0 NoC BCM ("SN4", qns_pcie_mem_noc) */
  RPMH_RES Bcm;
  UINT32 BcmVote = 0U;
  if (CmdDbFind (CmdDb, 0x20000U, "SN4", &Bcm)) {
    UINT32 Vote = 0x400U;
    UINT64 Unit = (UINT64)Bcm.Levels[0] | ((UINT64)Bcm.Levels[1] << 16);
    if (Bcm.LevelCount >= 3U && Unit && Bcm.Levels[2]) {
      UINT64 Scaled = (2000000ULL * Bcm.Levels[2] + 15ULL) / 16ULL;
      UINT64 X = (Scaled * 1000ULL + Unit - 1ULL) / Unit;
      Vote = (X < 1ULL) ? 1U : ((X > 0x3FFFULL) ? 0x3FFFU : (UINT32)X);
    }
    RpmhSendOne (DrvMajor, Bcm.Address, (1U << 30) | (1U << 29) | (Vote << 14) | Vote);
    BcmVote = Vote;
  }
  DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: RPMh rails=%03x clka1=%u SN4=%x\n", VotedMask, RfOk ? 1U : 0U, BcmVote));
  AsciiSPrint (mCerroPcie0Diag, sizeof (mCerroPcie0Diag),
               "rails=%03x clka1=%u SN4=%x", VotedMask, RfOk ? 1U : 0U, BcmVote);
  FreePool (CmdDb);
  StallMs (20);
}

STATIC UINT8
PcieCrc8 (UINT16 Bdf)
{
  UINT8 Crc = 0U;
  UINT8 Bytes[2] = { (UINT8)(Bdf >> 8), (UINT8)(Bdf & 0xFFU) };
  for (UINTN i = 0; i < 2U; i++) {
    Crc ^= Bytes[i];
    for (UINTN Bit = 0; Bit < 8U; Bit++) {
      Crc = (Crc & 0x80U) ? (UINT8)((Crc << 1) ^ 7U) : (UINT8)(Crc << 1);
    }
  }
  return Crc;
}

STATIC VOID
SetupPcie0SmmuCoherentIdentity (VOID)
{
  CONST UINTN SmmuBase = (UINTN)PA_APPS_SMMU;
  CONST UINT16 Pcie0Streams[2] = { 0x1401U, 0x1400U };
  UINT32 Idr0 = MmioRead32 (SmmuBase + 0x20U);
  UINT32 Idr1 = MmioRead32 (SmmuBase + 0x24U);
  UINT32 SmrCount = Idr0 & 0xFFU;
  UINT32 Banks = Idr1 & 0xFFU;
  UINT32 PageSize = (Idr1 & (1U << 31)) ? 0x10000U : 0x1000U;
  UINT32 Pages = 1U << (((Idr1 >> 28) & 7U) + 1U);

  if (!(Idr0 & (1U << 30)) || SmrCount == 0U || SmrCount > 128U || Banks < 4U || Banks > 128U) {
    DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: SMMU abort idr0=%08x idr1=%08x\n", Idr0, Idr1));
    return;
  }

  BOOLEAN UsedCb[128];
  ZeroMem (UsedCb, sizeof (UsedCb));
  UINT32 Slots[2] = { 0xFFFFFFFFU, 0xFFFFFFFFU };
  UINT32 FoundSlots = 0U;

  for (UINT32 i = 0; i < SmrCount; i++) {
    UINT32 Smr  = MmioRead32 (SmmuBase + 0x800U + 4U * i);
    UINT32 S2cr = MmioRead32 (SmmuBase + 0xC00U + 4U * i);
    if (((S2cr >> 16) & 3U) == 0U) {
      UINT32 Cb = S2cr & 0xFFU;
      if (Cb < Banks) { UsedCb[Cb] = TRUE; }
    }
    if ((Smr & 0x80000000U) == 0U && FoundSlots < 2U) {
      Slots[FoundSlots++] = i;
    }
  }

  UINT32 SelCb[2] = { 0xFFFFFFFFU, 0xFFFFFFFFU };
  UINT32 FoundCbs = 0U;
  for (UINT32 cb = 1U; cb < Banks && FoundCbs < 2U; cb++) {
    if (UsedCb[cb]) { continue; }
    UINTN CbAddr = SmmuBase + (UINTN)(Pages + cb) * PageSize;
    UINT32 Sctlr = MmioRead32 (CbAddr + 0x00U);
    UINT32 Actlr = MmioRead32 (CbAddr + 0x04U);
    UINT32 Fsr   = MmioRead32 (CbAddr + 0x58U);
    UINT32 Cbar  = MmioRead32 (SmmuBase + PageSize + 4U * cb);
    UINT32 Cba2r = MmioRead32 (SmmuBase + PageSize + 0x800U + 4U * cb);
    if ((Sctlr & 0x61U) == 0U && Actlr == 3U && Fsr == 0U && Cbar == 0U && Cba2r == 0U) {
      SelCb[FoundCbs++] = cb;
    }
  }

  if (FoundSlots < 2U || FoundCbs < 2U) {
    DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: SMMU abort slots=%u cbs=%u\n", FoundSlots, FoundCbs));
    return;
  }

  for (UINT32 k = 0; k < 2U; k++) {
    UINT32 Cb = SelCb[k];
    UINTN  CbAddr = SmmuBase + (UINTN)(Pages + Cb) * PageSize;

    MmioWrite32 (CbAddr + 0x00U, 0U);
    MmioWrite32 (SmmuBase + PageSize + 0x800U + 4U * Cb, 1U);
    MmioWrite32 (SmmuBase + PageSize + 4U * Cb, 0x0001F300U);
    MmioWrite32 (CbAddr + 0x10U, 0x00000060U);
    MmioWrite32 (CbAddr + 0x20U, 0U);
    MmioWrite32 (CbAddr + 0x24U, 0U);
    MmioWrite32 (CbAddr + 0x28U, 0U);
    MmioWrite32 (CbAddr + 0x2CU, 0U);
    MmioWrite32 (CbAddr + 0x30U, 0x80A000A0U);
    MmioWrite32 (CbAddr + 0x34U, 0U);
    MmioWrite32 (CbAddr + 0x38U, 0U);
    MmioWrite32 (CbAddr + 0x3CU, 0U);
    MmioWrite32 (CbAddr + 0x00U, 0x0A5F00E0U);
    MemoryFence ();

    MmioWrite32 (SmmuBase + 0xC00U + 4U * Slots[k], Cb);
    MemoryFence ();
    MmioWrite32 (SmmuBase + 0x800U + 4U * Slots[k], 0x80000000U | Pcie0Streams[k]);
    MemoryFence ();
  }

  MmioWrite32 (SmmuBase + 0x70U, 0U);
  for (UINT32 n = 0; n < 100000U; n++) {
    if ((MmioRead32 (SmmuBase + 0x74U) & 1U) == 0U) { break; }
  }
  DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: SMMU OK 0x1401->CB%u 0x1400->CB%u GFSR=%08x\n",
          SelCb[0], SelCb[1], MmioRead32 (SmmuBase + 0x48U)));
}

STATIC EFI_STATUS
CerroPcie0BringUp (VOID)
{
  DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: Bringing up SM8650 PCIe0 RC + WCN7851 ECAM\n"));

  EnableSleepClkAndRails ();

  /* TLMM: PERST# low, CLKREQ# fn1, power-cycle WLAN_EN + assert BT_EN/SW_CTRL/WLAN_SW_CTRL */
  TlmmWrite (GPIO_PCIE0_PERST, FALSE);
  TlmmCfg   (GPIO_PCIE0_PERST, 0U, 0U, 1U, TRUE);
  TlmmCfg   (GPIO_PCIE0_CLKREQ, 1U, 0U, 3U, FALSE);

  TlmmWrite (GPIO_WLAN_EN, FALSE);
  TlmmCfg   (GPIO_WLAN_EN, 0U, 3U, 1U, TRUE);
  TlmmCfg   (GPIO_BT_EN, 0U, 3U, 1U, TRUE);
  TlmmCfg   (GPIO_SW_CTRL, 0U, 3U, 0U, TRUE);
  TlmmCfg   (GPIO_WLAN_SW_CTRL, 0U, 3U, 0U, TRUE);
  StallMs (120);

  TlmmWrite (GPIO_BT_EN, TRUE);
  TlmmWrite (GPIO_SW_CTRL, TRUE);
  TlmmWrite (GPIO_WLAN_SW_CTRL, TRUE);
  TlmmWrite (GPIO_WLAN_EN, TRUE);
  StallMs (60);

  /* GCC PCIe0 + PHY GDSCs (SM8650 collapse_ctrl = 0x5214C) */
  UINT32 Col = MmioRead32 ((UINTN)(PA_GCC + GCC_COLLAPSE));
  MmioWrite32 ((UINTN)(PA_GCC + GCC_COLLAPSE), Col & ~((1U << 0) | (1U << 3)));
  for (UINT32 i = 0; i < 200U; i++) {
    if ((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_GDSC)) & (1U << 31)) &&
        (MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_GDSC)) & (1U << 31))) {
      break;
    }
    gBS->Stall (10);
  }
  UINT32 GdscOk = ((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_GDSC)) >> 31) & 1U) |
                  (((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_GDSC)) >> 31) & 1U) << 1);
  if (GdscOk != 3U) {
    DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: GDSC fail=%x\n", GdscOk));
    DiagAppend (" GDSC_FAIL=%x", GdscOk, 0, 0);
    return EFI_SUCCESS;
  }

  /* GCC RCGs, Pipe Mux (TCXO=2), Branch Votes, TCSR PCIE0 CLKREF (0x01FF1100) */
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_AUX_RCG + 4U), 0U);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_AUX_RCG), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_AUX_RCG)) | 1U);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_RCHNG_RCG + 4U), (6U << 8) | 5U);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_RCHNG_RCG), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_RCHNG_RCG)) | 1U);
  gBS->Stall (500);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX), (MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX)) & ~3U) | 2U);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_VOTE_8), MmioRead32 ((UINTN)(PA_GCC + GCC_VOTE_8)) | GCC_VOTE8_BITS);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_VOTE_0), MmioRead32 ((UINTN)(PA_GCC + GCC_VOTE_0)) | GCC_VOTE0_BITS);
  MmioWrite32 ((UINTN)PA_TCSR_PCIE0_CLKREF, MmioRead32 ((UINTN)PA_TCSR_PCIE0_CLKREF) | 1U);
  gBS->Stall (200);

  /* Check voted non-skip branches (ignore CLK_OFF when HWCG bit 1 is set) */
  STATIC CONST UINT32 Branches[6] = {
    0x6B020U, 0x6B038U, 0x6B03CU, 0x6B01CU, 0x10058U, 0x6B054U
  };
  UINT32 OffMask = 0U;
  for (UINT32 i = 0; i < 6U; i++) {
    UINT32 V = MmioRead32 ((UINTN)(PA_GCC + Branches[i]));
    if ((V & (1U << 31)) != 0U && (V & 2U) == 0U) { OffMask |= (1U << i); }
  }
  if (OffMask != 0U) {
    DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: GCC branches_off=%x aborting\n", OffMask));
    DiagAppend (" CLK_OFF=%x", OffMask, 0, 0);
    return EFI_SUCCESS;
  }

  /* Assert & deassert BCR resets */
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR)) | 1U);
  gBS->Stall (1000);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR)) & ~1U);
  gBS->Stall (1000);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR)) | 1U);
  gBS->Stall (1000);
  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR)) & ~1U);
  gBS->Stall (1000);

  /* PARF 2.7.0 init (keep REQ_NOT_ENTR_L1 bit 5 SET) */
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DEVICE_TYPE), 4U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL), MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL)) | (1U << 5));
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_PHY_CTRL), MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_PHY_CTRL)) & ~1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DBI_BASE), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DBI_BASE_HI), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SYS_CTRL), 0x0000365EU);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_MHI_CLK_RST), MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_MHI_CLK_RST)) | (1U << 4));
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x022CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x0508U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SLV_SPACE), 0x04000000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SLV_SPACE_HI), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_AXI_HALT), MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_AXI_HALT)) | (1U << 31));

  /* QMP Gen3 x2 PHY tables */
  MmioWrite32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_POWER_DOWN_CTRL),
               MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_POWER_DOWN_CTRL)) | 3U);
  for (UINTN i = 0; i < ARRAY_SIZE (mPhySerdes); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhySerdes[i].Offset), mPhySerdes[i].Value);
  }
  for (UINTN i = 0; i < ARRAY_SIZE (mPhyTx); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyTx[i].Offset), mPhyTx[i].Value);
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyTx[i].Offset + WIFI_PHY_TX2_DELTA), mPhyTx[i].Value);
  }
  for (UINTN i = 0; i < ARRAY_SIZE (mPhyRx); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyRx[i].Offset), mPhyRx[i].Value);
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyRx[i].Offset + WIFI_PHY_RX2_DELTA), mPhyRx[i].Value);
  }
  for (UINTN i = 0; i < ARRAY_SIZE (mPhyPcs); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyPcs[i].Offset), mPhyPcs[i].Value);
  }
  for (UINTN i = 0; i < ARRAY_SIZE (mPhyPcsMisc); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mPhyPcsMisc[i].Offset), mPhyPcsMisc[i].Value);
  }

  MmioWrite32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX), MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX)) & ~3U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_SW_RESET), MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_SW_RESET)) & ~1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_START_CTRL), MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_START_CTRL)) | 3U);
  gBS->Stall (1000);

  BOOLEAN PhyReady = FALSE;
  for (UINT32 p = 0; p < 200U; p++) {
    if ((MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_PCS_STATUS1)) & (1U << 6)) == 0U) {
      PhyReady = TRUE;
      break;
    }
    gBS->Stall (100);
  }
  if (!PhyReady) {
    UINT32 PcsSt = MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_PCS_STATUS1));
    DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: PHY timeout pcs_st1=%08x\n", PcsSt));
    DiagAppend (" PHY_TO=%08x", PcsSt, 0, 0);
    return EFI_SUCCESS;
  }
  StallMs (10);

  /* Pre-PERST + EQ + LTSSM sequence */
  UINT32 RootLinkCap = MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x007CU));
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U), MmioRead32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U)) & ~1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U), MmioRead32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U)) | (1U << 8));
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0714U), MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0714U)) | (1U << 5));

  /* Release PERST# (GPIO 94 HIGH) */
  StallMs (100);
  TlmmWrite (GPIO_PCIE0_PERST, TRUE);
  gBS->Stall (1000);

  /* Gen3/Gen4 EQ presets + 4 KiB Max Read Request */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x080CU), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x080CU)) & ~0x1F00U) | (1U << 8));
  for (UINT32 Gen = 3U; Gen <= (RootLinkCap & 15U) && Gen <= 4U; Gen++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0890U), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0890U)) & ~(3U << 24)) | ((Gen - 3U) << 24));
    MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x08A8U), MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x08A8U)) & ~0xFFFF00U);
    MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0890U), MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0890U)) & ~1U);
    MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x08ACU), MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x08ACU)) & ~0x1FU);
  }
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) | 1U);
  if ((RootLinkCap & 15U) >= 3U) { MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0154U), 0x55555555U); }
  if ((RootLinkCap & 15U) >= 4U) { MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0188U), 0x55555555U); }
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) & ~1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x00A0U), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x00A0U)) & ~15U) | 1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0078U), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0078U)) & ~0x7000U) | 0x5000U);

  /* Start LTSSM and wait for link L0 */
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_LTSSM), MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_LTSSM)) | (1U << 8));
  UINT32 LinkMs = 0U;
  UINT32 ElbiSt = 0U, Lnk = 0U;
  for (; LinkMs < 800U; LinkMs++) {
    ElbiSt = MmioRead32 ((UINTN)(PA_PCIE0_ELBI + 0x08U));
    Lnk    = MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT));
    if ((ElbiSt & 0x400U) && (Lnk & (1U << 29))) { break; }
    StallMs (1);
  }
  DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: LinkMs=%u Elbi=%08x LnkSta=%08x\n", LinkMs, ElbiSt, Lnk));
  if (LinkMs >= 800U) {
    DiagAppend (" NO_LINK elbi=%08x lnk=%08x", ElbiSt, Lnk, 0);
    return EFI_SUCCESS;
  }

  /* Post-link DBI tuning */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x070CU), MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x070CU)) | (1U << 15));
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0B40U), 20U);

  /* Root Port bridge setup: Primary 0, Secondary 1, Sub 1; MEM 0x60300000..0x63FFFFFF; RP MEM+BME */
  UINT32 RootBus = (MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_BUS_NUMBERS)) & 0xFF000000U) | 0x00010100U;
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_BUS_NUMBERS), RootBus);
  /* Same layout Linux assigns on this phone: RP BAR0 (4 KiB) at 0x60300000, bridge
     window 0x60400000..0x605FFFFF for the 2 MiB WCN7851 BAR0. The window must not
     cover the whole _CRS range: Windows keeps it as boot config, finds no room for
     the port's own BAR0 and fails it with Code 12 / STATUS_CONFLICTING_ADDRESSES. */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MEM_BASE_LIMIT), 0x60506040U);
  /* Close I/O (base > limit; _CRS has no I/O) and prefetchable windows, as pci_setup_bridge() */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0030U), 0x0000FFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x001CU), 0x000000F0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0030U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x002CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0024U), 0x0000FFF0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0028U), 0xFFFFFFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_COMMAND), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_COMMAND)) & 0xFFFFU) | 0x0006U);

  /* Identity of the visible Root Port, as dw_pcie_setup_rc() does in Linux.
     The DWC core resets with a non-bridge class code, so Windows bound no driver
     to 17CB:0113 (Code 28) and never enumerated bus 1 with the WCN7851 on it. */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) | 1U);
  UINT32 OldClass = MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0008U));
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0008U), (OldClass & 0xFFU) | 0x06040000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0010U), 0x60300000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0014U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x003CU), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x003CU)) & 0xFFFF00FFU) | 0x0100U);
  /* Slot Capabilities: soldered chip, so no hot-plug / surprise; no command-completed support */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0084U), (MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0084U)) & ~0x60U) | (1U << 18));
  /* MSI capability: advertise 1 vector instead of 32 (Multiple Message Capable = 0).
     Otherwise Windows gives the Root Port the whole 32-SPI MSI frame and the WCN7851,
     which has no INTx fallback, fails with Code 12. */
  UINT32 MsiBefore = 0U, MsiAfter = 0U;
  UINT32 RpCap = MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0034U)) & 0xFCU;
  for (UINT32 g = 0; g < 48U && RpCap >= 0x40U; g++) {
    UINT32 W = MmioRead32 ((UINTN)(PA_PCIE0_DBI + RpCap));
    if ((W & 0xFFU) == 0x05U) {
      MsiBefore = W;
      MmioWrite32 ((UINTN)(PA_PCIE0_DBI + RpCap), W & ~((7U << 17) | (7U << 20)));
      MsiAfter = MmioRead32 ((UINTN)(PA_PCIE0_DBI + RpCap));
      break;
    }
    RpCap = (W >> 8) & 0xFCU;
  }
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) & ~1U);
  DiagAppend (" RP=%08x->%08x hdr=%08x", OldClass, MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0008U)),
              MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x000CU)));
  DiagAppend (" MSI@%02x=%08x->%08x", RpCap, MsiBefore, MsiAfter);
  DiagAppend (" BAR0=%08x IO=%08x MEM=%08x", MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x0010U)),
              MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x001CU)), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MEM_BASE_LIMIT)));

  /* 3-Slot Outbound iATU at 0x60001000 */
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x004U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x000U), 4U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x008U), 0x60100000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x00CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x010U), 0x60107FFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x014U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x018U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x004U), (1U << 31) | (1U << 28));

  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x204U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x200U), 5U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x208U), 0x60108000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x20CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x210U), 0x601FFFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x214U), 0xFF000000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x218U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x204U), (1U << 31));

  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x404U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x400U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x408U), 0x60300000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x40CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x410U), 0x63FFFFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x414U), 0x60300000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x418U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x404U), (1U << 31));
  gBS->Stall (1000);

  /* Probe endpoint ID ONLY */
  UINT32 Ep00 = 0xFFFFFFFFU;
  for (UINT32 n = 0; n < 200U; n++) {
    Ep00 = MmioRead32 ((UINTN)PA_PCIE0_CFG);
    if (Ep00 != 0U && Ep00 != 0xFFFFFFFFU) { break; }
    StallMs (1);
  }
  UINT32 Subsys = MmioRead32 ((UINTN)(PA_PCIE0_CFG + 0x2CU));

  /* Hard-disable ASPM, CLKPM, and L1SS on both RC and WCN7851 EP */
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) | 1U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x007CU),
               MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x007CU)) & ~((3U << 10) | (1U << 18)));
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT),
               (MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT)) & 0xFFFFU) & ~0x0103U);
  UINT32 ExtOff = 0x100U;
  for (UINT32 g = 0; g < 32U && ExtOff >= 0x100U && ExtOff < 0x1000U; g++) {
    UINT32 Hdr = MmioRead32 ((UINTN)(PA_PCIE0_DBI + ExtOff));
    if (Hdr == 0U || Hdr == 0xFFFFFFFFU) { break; }
    if ((Hdr & 0xFFFFU) == 0x001EU) {
      MmioWrite32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x04U),
                   MmioRead32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x04U)) & ~0x1FU);
      MmioWrite32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x08U),
                   MmioRead32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x08U)) & ~0x0FU);
      break;
    }
    ExtOff = (Hdr >> 20) & 0xFFCU;
  }
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1)) & ~1U);

  if (Ep00 != 0U && Ep00 != 0xFFFFFFFFU) {
    UINT32 Cap = MmioRead32 ((UINTN)(PA_PCIE0_CFG + 0x34U)) & 0xFCU;
    for (UINT32 g = 0; g < 48U && Cap >= 0x40U && Cap < 0x100U; g++) {
      UINT32 W = MmioRead32 ((UINTN)(PA_PCIE0_CFG + Cap));
      if (W == 0U || W == 0xFFFFFFFFU) { break; }
      if ((W & 0xFFU) == 0x10U) {
        UINT32 Lc = MmioRead32 ((UINTN)(PA_PCIE0_CFG + Cap + 0x10U));
        MmioWrite32 ((UINTN)(PA_PCIE0_CFG + Cap + 0x10U), (Lc & 0xFFFFU) & ~0x0103U);
        break;
      }
      Cap = (W >> 8) & 0xFCU;
    }
    ExtOff = 0x100U;
    for (UINT32 g = 0; g < 32U && ExtOff >= 0x100U && ExtOff < 0x1000U; g++) {
      UINT32 Hdr = MmioRead32 ((UINTN)(PA_PCIE0_CFG + ExtOff));
      if (Hdr == 0U || Hdr == 0xFFFFFFFFU) { break; }
      if ((Hdr & 0xFFFFU) == 0x001EU) {
        MmioWrite32 ((UINTN)(PA_PCIE0_CFG + ExtOff + 0x08U),
                     MmioRead32 ((UINTN)(PA_PCIE0_CFG + ExtOff + 0x08U)) & ~0x0FU);
        break;
      }
      ExtOff = (Hdr >> 20) & 0xFFCU;
    }
  }
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL),
               MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL)) | (1U << 5));

  /* CRC-8 SID hash: 0x0100 -> relSID=1 -> 0x1401 */
  UINT32 SidCfg = MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS));
  if (!(SidCfg & 1U)) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS), SidCfg | 1U);
    MemoryFence ();
  }
  for (UINT32 i = 0; i < 256U; i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_HASH_BASE + 4U * i), 0U);
  }
  UINT8 h1 = PcieCrc8 (0x0100U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_HASH_BASE + 4U * h1), 0x01000100U);
  MemoryFence ();
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS), SidCfg & ~1U);
  MemoryFence ();

  /* Disable GIC-600 ITS (0x17140000); MADT GIC_MSI_FRAME(13) at 0x17110000 owns MSI SPIs 800..831 */
  UINT32 ItsCtlr = MmioRead32 ((UINTN)PA_GIC_ITS);
  if (ItsCtlr & 1U) {
    MmioWrite32 ((UINTN)PA_GIC_ITS, ItsCtlr & ~1U);
    for (UINT32 q = 0; q < 1000U; q++) {
      if (MmioRead32 ((UINTN)PA_GIC_ITS) & (1U << 31)) { break; }
      gBS->Stall (10);
    }
  }

  DEBUG ((DEBUG_ERROR, "CerroPcie0Dxe: OK EP=%08x SUB=%08x h1=0x%02x\n", Ep00, Subsys, h1));
  DiagAppend (" L0(%ums) EP=%08x SUB=%08x", LinkMs, Ep00, Subsys);
  SetupPcie0SmmuCoherentIdentity ();
  return EFI_SUCCESS;
}

/* Поток USB (SID 0x40): прошивка оставляет SCTLR=0xE0, то есть доступ мимо кэша, а ACPI объявляет _CCA=1.
   xHCI Windows читал устаревшие адреса, и SoC сбрасывался. Ставим атрибуты как у рабочего потока UFS. */
VOID
CerroUsbSmmuCoherent (VOID)
{
  CONST UINTN Base = (UINTN)PA_APPS_SMMU;
  UINT32 Num = MmioRead32 (Base + 0x20U) & 0xFFU;
  UINT32 Cb = 0xFFFFFFFFU, Found = 0U, Sharers = 0U;

  if (Num > 128U) { Num = 128U; }
  for (UINT32 i = 0; i < Num; i++) {
    if (MmioRead32 (Base + 0x800U + 4U * i) == 0x80000040U) { Cb = MmioRead32 (Base + 0xC00U + 4U * i); Found++; }
  }
  for (UINT32 i = 0; i < Num; i++) {
    if ((MmioRead32 (Base + 0x800U + 4U * i) & 0x80000000U) != 0U && MmioRead32 (Base + 0xC00U + 4U * i) == Cb) { Sharers++; }
  }
  if (Found != 1U || Cb > 82U || Sharers != 1U) {
    BootLog (L"USB SMMU: skip (found=%u cb=%x sharers=%u)\n", Found, Cb, Sharers);
    return;
  }
  UINTN  Reg = Base + 0x80000U + (UINTN)Cb * 0x1000U;
  UINT32 Old = MmioRead32 (Reg);
  if (Old == 0xE0U) {
    MmioWrite32 (Reg, 0x0A9F00E0U);
    MemoryFence ();
  }
  BootLog (L"USB SMMU: CB%u SCTLR %08x -> %08x\n", Cb, Old, MmioRead32 (Reg));
  DEBUG ((DEBUG_ERROR, "CerroUsbSmmu: CB%u SCTLR %08x -> %08x\n", Cb, Old, MmioRead32 (Reg)));
}

STATIC BOOLEAN mCerroPcie0Done = FALSE;

VOID
CerroPcie0BringUpForWindows (VOID)
{
  if (!mCerroPcie0Done) {
    mCerroPcie0Done = TRUE;
    (VOID)CerroPcie0BringUp ();
  }
  BootLog (L"PCIe0: %a\n", mCerroPcie0Diag);
}
