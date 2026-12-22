#pragma once

#include <drogon/orm/DbClient.h>

#include <functional>

namespace db {

// Runs `work` in one transaction and returns once the COMMIT has landed.
//
// Any exception from `work` rolls back and propagates; a COMMIT that fails or
// does not answer throws std::runtime_error. Both matter because Drogon
// commits from the transaction's destructor: without the rollback a
// half-finished change would be committed on its way out of the exception,
// and without the wait a caller could report success for a change that was
// then lost.
//
// Blocking: call it from a worker thread, never from an event loop.
void inTransaction(
    const drogon::orm::DbClientPtr& client,
    const std::function<void(const drogon::orm::DbClientPtr&)>& work);

} // namespace db
