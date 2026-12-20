/// <lua_module>Net</lua_module>
BEGIN_NS(ecl::lua::net)

using namespace bg3se::lua::net;

void PostMessageToServer(lua_State* L, StringView channel, StringView payload, std::optional<Guid> moduleGuid,
    std::optional<FunctionRef> requestHandler, std::optional<RequestId> replyId, std::optional<bool> binary)
{
    if (moduleGuid 
        && gExtender->GetServer().HasExtensionState()
        && gExtender->GetConfig().LocalMessagePassing) {

        auto server = GetStaticSymbols().GetEoCServer()->GameServer;
        if (server) {
            auto localUserId = server->GetLocalUserId();

            // Fall back to normal network message passing if we're unable to look up info for the local user
            if (localUserId) {
                bg3se::net::LocalMessage msg;
                if (BuildMessage(L, msg, *localUserId, channel, payload, moduleGuid, requestHandler, replyId, binary.value_or(false))) {
                    gExtender->GetServer().GetNetworkManager().PushLocalMessage(std::move(msg));
                }
                return;
            }
        }
    }
    
    auto& networkMgr = gExtender->GetClient().GetNetworkManager();
    auto msg = BuildMessage(L, ReservedUserId, channel, payload, moduleGuid, requestHandler, replyId, binary.value_or(false));
    if (msg != nullptr) {
        networkMgr.Send(msg);
    }
}

bool IsHost()
{
    auto state = GetStaticSymbols().GetServerState();
    return state && state != esv::GameState::Uninitialized;
}

uint32_t Version()
{
    return (uint32_t)gExtender->GetClient().GetNetworkManager().SharedVersion();
}

// These are distinct fields on the current client, including on a LAN guest.
// Avoid returning retained values after the player has left the running game.
std::optional<FixedString> GetGameId()
{
    auto const& symbols = GetStaticSymbols();
    auto state = symbols.GetClientState();
    auto client = symbols.GetEoCClient();
    if (state && *state == ecl::GameState::Running && client && client->GameId) {
        return client->GameId;
    }
    return {};
}

std::optional<FixedString> GetGameSessionId()
{
    auto const& symbols = GetStaticSymbols();
    auto state = symbols.GetClientState();
    auto client = symbols.GetEoCClient();
    if (state && *state == ecl::GameState::Running && client && client->CurrentGameSession) {
        return client->CurrentGameSession;
    }
    return {};
}

void RegisterNetLib()
{
    DECLARE_MODULE(Net, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(PostMessageToServer)
    MODULE_FUNCTION(IsHost)
    MODULE_FUNCTION(GetGameId)
    MODULE_FUNCTION(GetGameSessionId)
    MODULE_FUNCTION(Version)
    END_MODULE()
}

END_NS()
