#include <Uefi.h>

EFI_STATUS
SetWinloadProtection (IN BOOLEAN Enable)
{
  (VOID)Enable;
  return EFI_SUCCESS;
}

EFI_STATUS
LocateMemoryAttributeProtocol (VOID)
{
  return EFI_SUCCESS;
}
