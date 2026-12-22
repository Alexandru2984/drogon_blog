#include "Db.h"

#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>

namespace db {

void inTransaction(
    const drogon::orm::DbClientPtr& client,
    const std::function<void(const drogon::orm::DbClientPtr&)>& work)
{
    auto committed = std::make_shared<std::promise<bool>>();
    auto outcome   = committed->get_future();
    {
        auto tx = client->newTransaction(
            [committed](bool ok) { committed->set_value(ok); });
        try {
            work(tx);
        } catch (...) {
            tx->rollback();
            throw;
        }
    }   // the last reference goes away here, which issues the COMMIT
    if (outcome.wait_for(std::chrono::seconds(30)) != std::future_status::ready ||
        !outcome.get())
        throw std::runtime_error("transaction was not committed");
}

} // namespace db
