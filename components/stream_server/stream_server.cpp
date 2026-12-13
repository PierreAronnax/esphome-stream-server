/* Copyright (C) 2020-2021 Oxan van Leeuwen
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "stream_server.h"

#include "esphome/core/log.h"
#include "esphome/core/util.h"

#if ESPHOME_VERSION_CODE >= VERSION_CODE(2021, 10, 0)
#include "esphome/components/network/util.h"
#endif


static const char *TAG = "streamserver";
static const int BUF_SIZE = 256;
static const int LINE_SIZE = 80;

using namespace esphome;

void StreamServerComponent::setup() {
    ESP_LOGCONFIG(TAG, "Setting up stream server...");
    this->recv_buf_.reserve(BUF_SIZE);

    this->server_ = AsyncServer(this->port_);
    this->server_.begin();
    this->server_.onClient([this](void *h, AsyncClient *tcpClient) {
        if(tcpClient == nullptr)
            return;

        this->clients_.push_back(std::unique_ptr<Client>(new Client(tcpClient, this->recv_buf_)));
    }, this);
}

void StreamServerComponent::loop() {
    this->cleanup();
    this->read();
    this->write();
}

void StreamServerComponent::cleanup() {
    auto discriminator = [](std::unique_ptr<Client> &client) { return !client->disconnected; };
    auto last_client = std::partition(this->clients_.begin(), this->clients_.end(), discriminator);
    for (auto it = last_client; it != this->clients_.end(); it++)
        ESP_LOGD(TAG, "Client %s disconnected", (*it)->identifier.c_str());

    this->clients_.erase(last_client, this->clients_.end());
}

char * StreamServerComponent::readline(char *buf, int len) {
    static char line[LINE_SIZE];
    static int pos = 0;

    while (len--) {
        char c = *buf++;
        switch (c) {
            case '\n': // Ignore new-lines
                break;
            case '\r': // Return on CR
                line[pos] = 0;
                pos = 0; // Reset position index ready for next time
                return line;
            default:
                if (pos < LINE_SIZE-1) {
                    line[pos++] = c;
                }
                break;
        }
    }

    // No end of line has been found, so return NULL.
    return NULL;
}

void StreamServerComponent::read() {
    char *line;
    int len;
    while ((len = this->stream_->available()) > 0) {
        char buf[BUF_SIZE];
        len = std::min(len, (int)sizeof(buf));
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2021, 10, 0)
        this->stream_->read_array(reinterpret_cast<uint8_t*>(buf), len);
#else
        this->stream_->readBytes(buf, len);
#endif

        if ((line = readline(buf, len))) {
            readline_sensor->publish_state(line);
        }

        for (auto const& client : this->clients_)
            client->tcp_client->write(buf, len);
    }
}

void StreamServerComponent::write() {
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2021, 10, 0)
    this->stream_->write_array(this->recv_buf_);
    this->recv_buf_.clear();
#else
    size_t len;
    while ((len = this->recv_buf_.size()) > 0) {
        this->stream_->write(this->recv_buf_.data(), len);
        this->recv_buf_.erase(this->recv_buf_.begin(), this->recv_buf_.begin() + len);
    }
#endif
}

void StreamServerComponent::dump_config() {
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 2, 0)
    char address[esphome::network::IP_ADDRESS_BUFFER_SIZE]{};
    esphome::network::get_ip_addresses().front().str_to(address);
#else
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2024, 3, 0)
    const auto address_string = esphome::network::get_ip_addresses().front().str();
#elif ESPHOME_VERSION_CODE >= VERSION_CODE(2021, 10, 0)
    const auto address_string = esphome::network::get_ip_address().str();
#else
    const auto address_string = network_get_address();
#endif
    const char *address = address_string.c_str();
#endif

    ESP_LOGCONFIG(TAG, "Stream Server:");
    ESP_LOGCONFIG(TAG, "  Address: %s:%u", address, this->port_);
}

void StreamServerComponent::on_shutdown() {
    for (auto &client : this->clients_)
        client->tcp_client->close(true);
}

StreamServerComponent::Client::Client(AsyncClient *client, std::vector<uint8_t> &recv_buf) :
        tcp_client{client}, identifier{client->remoteIP().toString().c_str()}, disconnected{false} {
    ESP_LOGD(TAG, "New client connected from %s", this->identifier.c_str());

    this->tcp_client->onError(     [this](void *h, AsyncClient *client, int8_t error)  { this->disconnected = true; });
    this->tcp_client->onDisconnect([this](void *h, AsyncClient *client)                { this->disconnected = true; });
    this->tcp_client->onTimeout(   [this](void *h, AsyncClient *client, uint32_t time) { this->disconnected = true; });

    this->tcp_client->onData([&](void *h, AsyncClient *client, void *data, size_t len) {
        if (len == 0 || data == nullptr)
            return;

        auto buf = static_cast<uint8_t *>(data);
        recv_buf.insert(recv_buf.end(), buf, buf + len);
    }, nullptr);
}

StreamServerComponent::Client::~Client() {
    delete this->tcp_client;
}
