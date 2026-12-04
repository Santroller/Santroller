#include "usb/auth_source.hpp"

void AuthSource::submit(std::shared_ptr<AuthRequest> request)
{
    request->state = AuthRequest::State::Queued;
    m_queue.push_back(std::move(request));
    task();
}

void AuthSource::task()
{
    while (true)
    {
        if (m_running && !m_running->finished())
        {
            return;
        }
        m_running.reset();
        if (m_queue.empty())
        {
            return;
        }
        m_running = std::move(m_queue.front());
        m_queue.pop_front();
        m_running->state = AuthRequest::State::Running;
        start(*m_running);
    }
}

void AuthSource::fail_all()
{
    if (m_running)
    {
        if (!m_running->finished())
        {
            abort(*m_running);
        }
        m_running->state = AuthRequest::State::Failed;
        m_running.reset();
    }
    for (auto &request : m_queue)
    {
        request->state = AuthRequest::State::Failed;
    }
    m_queue.clear();
}
