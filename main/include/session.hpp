#pragma once

#include <boost/asio.hpp>
#include <array>
#include <cstddef>
#include <deque>
#include <memory>
#include <string>

namespace payment_gateway {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(asio::io_context& io, tcp::endpoint destination);
    tcp::socket& client();
    void start();

private:
    void read_client();
    void read_authorizer();
    void process_pending_requests();
    void enqueue_client_frame(const std::string& payload);
    void flush_client_writes();
    void enqueue_authorizer_frame(const std::string& frame);
    void flush_authorizer_writes();
    static void half_close(tcp::socket& socket);
    void finish_if_done();
    void stop();
    void observe_responses(const char* data, std::size_t size);

    tcp::socket client_;
    tcp::socket authorizer_;
    tcp::endpoint destination_;
    std::array<char, 16384> to_authorizer_{};
    std::array<char, 16384> to_client_{};
    std::string pending_requests_;
    std::string pending_responses_;
    std::deque<std::string> client_write_queue_;
    std::deque<std::string> authorizer_write_queue_;
    bool writing_client_ = false;
    bool writing_authorizer_ = false;
    bool client_eof_ = false;
    bool authorizer_eof_ = false;
    bool stopped_ = false;
};

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination);


}
