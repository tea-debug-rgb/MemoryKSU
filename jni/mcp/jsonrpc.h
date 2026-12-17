#pragma once
#include "json.h"
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace memk::mcp {
// Recheck under the scheduler's manager lock before admission, and at native
// operation checkpoints. Captures the specific enabled period, never the current one.
using Admission=std::function<bool()>;
using Handler=std::function<Json(std::string_view,const Json&,const Admission&)>;
using Audit=std::function<bool(std::string_view,std::string_view,std::string&)>;
using Headers=std::map<std::string,std::string>; // lowercase field names
struct RpcReply {int status=200;Json body;bool empty=false;};
Json rpcError(const Json& id,int code,std::string message,Json data=Json::null());
RpcReply dispatchRpc(std::string_view body,const Headers& headers,const Handler& handler,
                     const Audit& audit,std::string_view peer,const Admission& authorized);
} // namespace memk::mcp
