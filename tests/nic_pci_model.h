/* PCI configuration mechanism 1 model shared by the NIC driver tests. */
#include <kilons/pci.h>
#include <assert.h>
static unsigned nic_present=1, nic_reject;
static uint16_t nic_commands[3];
uint32_t pci_test_read32(uint32_t addr) {
    unsigned bdf=(addr>>8)&0xffffU;
    if(bdf<PCI_TEST_FIRST_BDF || (bdf-PCI_TEST_FIRST_BDF)%8 ||
       (bdf-PCI_TEST_FIRST_BDF)/8>=nic_present)return UINT32_MAX;
    unsigned index=(bdf-PCI_TEST_FIRST_BDF)/8;
    switch(addr&0xfcU) {
    case 0:return PCI_TEST_ID;
    case 4:return nic_commands[index];
    case 8:return 0x02000001U;
    case 0x0c:return 0;
    case 0x10:return PCI_TEST_BAR;
    case 0x14:return 0xc001U;
    default:return 0;
    }
}
void pci_test_write16(uint32_t addr,uint16_t value) {
    unsigned bdf=(addr>>8)&0xffffU;
    assert(bdf>=PCI_TEST_FIRST_BDF && !( (bdf-PCI_TEST_FIRST_BDF)%8) &&
           (bdf-PCI_TEST_FIRST_BDF)/8<nic_present);
    assert((addr&0xfcU)==4);
    unsigned index=(bdf-PCI_TEST_FIRST_BDF)/8;
    if(nic_reject==index+1 && (value&PCI_COMMAND_BUS_MASTER))return;
    nic_commands[index]=value;
}
