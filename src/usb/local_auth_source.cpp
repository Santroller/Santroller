#include "usb/auth_source.hpp"
#include "devices/usb/host/hid/hid_host.h"

void LocalHidAuthSource::start(AuthRequest &request)
{
    bool ok = true;
    if (request.op == AuthRequest::Op::Set)
    {
        m_host->set_report(request.report_id, HID_REPORT_TYPE_FEATURE, request.data, request.len, &ok);
    }
    else
    {
        uint16_t const want = request.len > AuthRequest::MAX_LEN ? AuthRequest::MAX_LEN : request.len;
        uint32_t const got = m_host->get_report(request.report_id, HID_REPORT_TYPE_FEATURE, request.data, want, &ok);
        request.len = ok ? static_cast<uint16_t>(got) : 0;
    }
    request.state = ok ? AuthRequest::State::Done : AuthRequest::State::Failed;
}
