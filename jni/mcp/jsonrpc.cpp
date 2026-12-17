#include "jsonrpc.h"

#include <stdexcept>
#include <utility>

// Authoritative dual-era contract, including complete results and mirrored headers:
// https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http
// https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning
// https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/schema/2026-07-28/schema.ts
// https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle
namespace memk::mcp {
namespace {
constexpr std::string_view modern="2026-07-28", legacy="2025-11-25";
constexpr std::string_view versionKey="io.modelcontextprotocol/protocolVersion";
constexpr std::string_view capabilitiesKey="io.modelcontextprotocol/clientCapabilities";
constexpr std::string_view infoKey="io.modelcontextprotocol/clientInfo";
bool stringIs(const Json* j,std::string_view value) {return j&&j->is(Json::Kind::String)&&j->text==value;}
std::string_view header(const Headers& h,const char* key) {auto it=h.find(key);return it==h.end()?std::string_view{}:it->second;}
Json versions() {return Json::list({Json::string(std::string(modern)),Json::string(std::string(legacy))});}
Json serverInfo() {return Json::dict({{"name",Json::string("MemoryKSU")},{"version",Json::string("1.0")}});}
Json capabilities() {return Json::dict({{"tools",Json::dict()}});}
RpcReply failure(const Json& id,int status,int code,std::string message,Json data=Json::null()) {return {status,rpcError(id,code,std::move(message),std::move(data)),false};}
bool implementation(const Json* j) {return j&&j->is(Json::Kind::Object)&&j->get("name")&&j->get("name")->is(Json::Kind::String)&&j->get("version")&&j->get("version")->is(Json::Kind::String);}
// Canonical RFC4648 decoding: reject bad padding and non-zero unused bits.
bool decodeHeader(std::string_view value,std::string& decoded) {
    if(value.size()<10||value.substr(0,8)!="=?base64?"||value.substr(value.size()-2)!="?=") {decoded=value;return true;}
    value=value.substr(8,value.size()-10);
    if(value.size()%4) return false;
    auto digit=[](char c)->int {if(c>='A'&&c<='Z') return c-'A';if(c>='a'&&c<='z') return c-'a'+26;if(c>='0'&&c<='9') return c-'0'+52;if(c=='+') return 62;if(c=='/') return 63;return -1;};
    for(size_t i=0;i<value.size();i+=4) {
        int a=digit(value[i]),b=digit(value[i+1]),c=value[i+2]=='='?0:digit(value[i+2]),d=value[i+3]=='='?0:digit(value[i+3]);
        if(a<0||b<0||c<0||d<0) return false;
        bool pad2=value[i+2]=='=',pad1=value[i+3]=='=';
        if((pad2&&!pad1)||((pad1||pad2)&&i+4!=value.size())||(pad2&&(b&15))||(!pad2&&pad1&&(c&3))) return false;
        decoded.push_back(static_cast<char>((a<<2)|(b>>4)));
        if(!pad2) decoded.push_back(static_cast<char>((b<<4)|(c>>2)));
        if(!pad1) decoded.push_back(static_cast<char>((c<<6)|d));
    } return true;
}
}
Json rpcError(const Json& id,int code,std::string message,Json data) {
    Json error=Json::dict({{"code",Json::integer(code)},{"message",Json::string(std::move(message))}});
    if(!data.is(Json::Kind::Null)) error.object.emplace("data",std::move(data));
    return Json::dict({{"jsonrpc",Json::string("2.0")},{"id",id},{"error",std::move(error)}});
}
RpcReply dispatchRpc(std::string_view body,const Headers& headers,const Handler& handler,const Audit& audit,std::string_view peer,const Admission& authorized) {
    // Never log headers, params, self-reported identities or exception messages: they can contain credentials.
    std::string auditError;
    if(!audit||!audit("mcp-session",peer,auditError)) return failure(Json::null(),503,-32603,"Audit unavailable");
    Json request;std::string error;
    if(!parseJson(body,request,error)) return failure(Json::null(),400,-32700,"Parse error");
    const Json* id=request.get("id"),*method=request.get("method"),*params=request.get("params");
    bool notification=!id;
    Json replyId=id&&(id->is(Json::Kind::String)||id->is(Json::Kind::Number))?*id:Json::null();
    if(!request.is(Json::Kind::Object)||!stringIs(request.get("jsonrpc"),"2.0")||!method||!method->is(Json::Kind::String)||
       (id&&!id->is(Json::Kind::String)&&!id->is(Json::Kind::Number))||request.get("result")||request.get("error"))
        return failure(replyId,400,-32600,"Invalid Request");
    if(params&&!params->is(Json::Kind::Object)) return failure(replyId,400,-32602,"Params must be an object");
    Json empty=Json::dict();const Json& p=params?*params:empty;
    const Json* meta=p.get("_meta");
    if(meta&&!meta->is(Json::Kind::Object)) return failure(replyId,400,-32602,"Invalid request metadata");
    const Json* metaVersion=meta?meta->get(versionKey):nullptr;
    bool initializing=method->text=="initialize";
    std::string_view version=header(headers,"mcp-protocol-version");
    // Only the legacy initialize request is allowed to omit the version header.
    bool isModern=metaVersion!=nullptr||version==modern;
    if(version.empty()&&initializing&&!isModern) {
        const Json* v=p.get("protocolVersion");
        if(v&&v->is(Json::Kind::String)) version=v->text;
    }
    if(version.empty()) return failure(replyId,400,-32020,"Missing MCP-Protocol-Version header");
    if(isModern&&(!stringIs(metaVersion,version)||header(headers,"mcp-protocol-version").empty())) return failure(replyId,400,-32020,"Protocol version header mismatch");
    if(version!=modern&&version!=legacy) return failure(replyId,400,-32022,"Unsupported protocol version",Json::dict({{"supported",versions()},{"requested",Json::string(std::string(version))}}));
    // Do not allow metadata to smuggle a legacy request past modern header validation.
    if(metaVersion&&version!=modern) return failure(replyId,400,-32602,"Per-request version metadata requires a modern version");
    if(version==modern&&!notification) {
        if(header(headers,"mcp-method")!=method->text) return failure(replyId,400,-32020,"Mcp-Method header mismatch");
        const Json* caps=meta?meta->get(capabilitiesKey):nullptr;
        if(!caps||!caps->is(Json::Kind::Object)) return failure(replyId,400,-32602,"Missing or invalid client capabilities");
        const Json* info=meta->get(infoKey);
        if(info&&!implementation(info)) return failure(replyId,400,-32602,"Invalid client information");
        const Json* source=nullptr;
        if(method->text=="tools/call"||method->text=="prompts/get") source=p.get("name");
        else if(method->text=="resources/read") source=p.get("uri");
        if(method->text=="tools/call"||method->text=="prompts/get"||method->text=="resources/read") {
            if(!source||!source->is(Json::Kind::String)) return failure(replyId,400,-32602,"Missing name or URI");
            auto it=headers.find("mcp-name");std::string decoded;
            const bool sentinel=it!=headers.end()&&it->second.starts_with("=?base64?")&&it->second.ends_with("?=");
            if(it==headers.end()||!decodeHeader(it->second,decoded)||decoded!=source->text||
               (sentinel&&source->text.starts_with("=?base64?")&&source->text.ends_with("?=")))
                return failure(replyId,400,-32020,"Mcp-Name header mismatch or ambiguous Base64 sentinel");
        }
    }
    const bool known=method->text=="tools/list"||method->text=="tools/call"||method->text=="ping"||method->text=="server/discover"||initializing||method->text=="notifications/initialized";
    std::string attribution(peer);attribution+=" method=";attribution+=known?method->text:"unknown";
    if(!audit("mcp-request",attribution,auditError)) return failure(replyId,503,-32603,"Audit unavailable");
    if(notification) {
        if(version==legacy&&method->text=="notifications/initialized") return {202,Json::null(),true};
        return failure(Json::null(),400,-32600,"Unsupported notification");
    }
    Json result;
    if(initializing&&version==legacy) {
        if(!stringIs(p.get("protocolVersion"),legacy)||!implementation(p.get("clientInfo"))||!p.get("capabilities")||!p.get("capabilities")->is(Json::Kind::Object)) return failure(replyId,400,-32602,"Invalid initialize parameters");
        // Stateless legacy transport: no session ID is minted or required.
        result=Json::dict({{"protocolVersion",Json::string(std::string(legacy))},{"capabilities",capabilities()},{"serverInfo",serverInfo()}});
    } else if(method->text=="server/discover"&&version==modern) {
        result=Json::dict({{"supportedVersions",versions()},{"capabilities",capabilities()}});
    } else if(method->text=="ping") result=Json::dict();
    else if(method->text=="tools/list"||method->text=="tools/call") {
        if(method->text=="tools/call") {
            const Json* name=p.get("name"),*arguments=p.get("arguments");
            if(!name||!name->is(Json::Kind::String)||name->text.empty()||(arguments&&!arguments->is(Json::Kind::Object))) return failure(replyId,400,-32602,"Invalid tools/call parameters");
        } else if(const Json* cursor=p.get("cursor");cursor&&!cursor->is(Json::Kind::String)) return failure(replyId,400,-32602,"Invalid cursor");
        if(!audit("mcp-tool",attribution,auditError)) return failure(replyId,503,-32603,"Audit unavailable");
        if(!handler) return failure(replyId,503,-32603,"Tool handler unavailable");
        if(!authorized||!authorized()) return failure(replyId,503,-32603,"Request authorization revoked");
        try {result=handler(method->text,p,authorized);}
        catch(const std::invalid_argument&) {return failure(replyId,400,-32602,"Invalid tool parameters");}
        catch(const std::exception&) {return failure(replyId,500,-32603,"Tool dispatch failed");}
        if(!result.is(Json::Kind::Object)) return failure(replyId,500,-32603,"Invalid tool result");
    } else return failure(replyId,version==modern?404:200,-32601,"Method not found");
    if(version==modern) {
        result.object.insert_or_assign("resultType",Json::string("complete"));
        if(method->text=="server/discover"||method->text=="tools/list") {
            result.object.insert_or_assign("ttlMs",Json::integer(0));
            result.object.insert_or_assign("cacheScope",Json::string("private"));
        }
        auto it=result.object.find("_meta");
        if(it==result.object.end()) it=result.object.emplace("_meta",Json::dict()).first;
        if(!it->second.is(Json::Kind::Object)) return failure(replyId,500,-32603,"Invalid result metadata");
        it->second.object.insert_or_assign("io.modelcontextprotocol/serverInfo",serverInfo());
    }
    return {200,Json::dict({{"jsonrpc",Json::string("2.0")},{"id",replyId},{"result",std::move(result)}}),false};
}
} // namespace memk::mcp
