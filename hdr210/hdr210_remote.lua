local mp = require 'mp'
local utils = require 'mp.utils'

local request_fields = {
    snapshot = {},
    set = {instance=true, profile_id=true, revision=true, key=true, value=true},
    batch = {instance=true, profile_id=true, revision=true, changes=true},
    create = {instance=true, profile_id=true, revision=true, name=true},
    select = {instance=true, profile_id=true, revision=true, target=true},
}

local function decode(action, json, new_id)
    local values = utils.parse_json(json)
    if type(values) ~= 'table' then return nil end
    if action == 'set' and values.changes ~= nil then action = 'batch' end
    local fields = request_fields[action]
    if not fields then return nil end
    for key in pairs(values) do
        if not fields[key] then return nil end
    end
    for key in pairs(fields) do
        if values[key] == nil then return nil end
    end
    values.action, values.new_id = action, new_id
    return values
end

return function(handle)
    local service = {}
    local timer, address, active_port, failure
    local failures = {
        invalid_listen = '监听地址或端口无效 / Invalid listen address or port',
        listen_failed = '无法监听端口 / Could not listen on port',
        random_unavailable = '无法生成访问令牌 / Could not generate access token',
        already_running = '服务已运行 / Service is already running',
    }

    local function stop()
        if timer then timer:kill() end
        if address then mp.hdr210_remote_stop() end
        timer, address, active_port, failure = nil, nil, nil, nil
    end

    local function poll()
        local id, action, json, new_id = mp.hdr210_remote_poll()
        if not id then return end
        local request = decode(action, json, new_id)
        if not request then
            mp.hdr210_remote_reply(id, 400, '{"error":"invalid_request"}')
            return
        end

        local ok, code, body = pcall(handle, request)
        if not ok then mp.msg.error(tostring(code)) end
        local reply = ok and utils.format_json(body)
        if reply then
            mp.hdr210_remote_reply(id, code, reply)
        else
            mp.hdr210_remote_reply(id, 500, '{"error":"player_error"}')
        end
    end

    function service.update(enabled, port)
        if address and enabled and port == active_port then return end
        stop()
        if not enabled then return end
        if mp.hdr210_remote_start then
            local bind = mp.get_opt('hdr210-remote-bind') or '127.0.0.1'
            local error
            address, error = mp.hdr210_remote_start(bind, port)
            if address then
                active_port = port
                timer = mp.add_periodic_timer(0.08, poll)
                mp.osd_message('HDR210 网页调试 · ' .. address, 10)
                mp.msg.info('HDR210 remote HTTP ready on port ' .. port)
                return
            end
            failure = failures[error] or '服务启动失败 / Service could not start'
        else
            failure = '此版本未编译远程调试服务 / Remote service unavailable in this build'
        end
        mp.msg.error(failure)
        mp.osd_message(failure, 5)
    end

    function service.status()
        if address then return '运行中 / Running · ' .. address end
        return failure or '关闭 / Off'
    end

    mp.register_event('shutdown', stop)
    return service
end
