#include "adl_command.h"
#include "../../core/ddc_packet.h"
#include "adl_session.h"

static int WriteBlock(int adapter, int display, const lg::InputCommand &command, int option)
{
    auto packet = lg::EncodeDdcWrite(command);
    if (adapter < 0 || display < 0 || !packet)
        return ADL_ERR_INVALID_PARAM;
    if (!InitializeAdl())
        return ADL_ERR;
    int received = 0;
    const int status = Adl().writeBlock(adapter, display, option, 0, static_cast<int>(packet->size()),
                                        reinterpret_cast<char *>(packet->data()), &received, nullptr);
    // Preserve the existing settling interval without sending a readback request.
    Sleep(700);
    return status;
}

int SendAdlCommand(int adapter, int display, const lg::InputCommand &command)
{
    return WriteBlock(adapter, display, command, 0);
}

int SendAdlDdc2Test(int adapter, int display, const lg::InputCommand &command)
{
    if (command.sourceAddress != 0x50 || command.featureCode != 0xf4 ||
        (command.value != 0x90 && command.value != 0x91 && command.value != 0xd0))
        return ADL_ERR_INVALID_PARAM;
    return WriteBlock(adapter, display, command, ADL_DDC_OPTION_SWITCHDDC2);
}
