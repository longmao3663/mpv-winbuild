local mp = require 'mp'
local utils = require 'mp.utils'

local bundled, defaults = ...
local M = {}
local root = mp.command_native({'expand-path', '~~/script-opts'}) .. '/'
local suffix = '.' .. tostring(utils.getpid())
local preferences_path = root .. 'hdr210-session.json'

local function decode(path)
    local file = io.open(path, 'rb')
    if not file then return nil end
    local data = file:read(1024 * 1024 + 1)
    file:close()
    if not data or #data > 1024 * 1024 then return nil end
    local value = utils.parse_json(data)
    return type(value) == 'table' and value or nil
end

local function read(path)
    return decode(path) or decode(path .. '.bak')
end

local function write(path, value)
    local json, err = utils.format_json(value)
    if not json then return nil, err end
    local temp = path .. suffix .. '.tmp'
    local file
    file, err = io.open(temp, 'wb')
    if not file then return nil, err end
    local written, write_error = file:write(json, '\n')
    local closed, close_error = file:close()
    if not written or not closed then
        os.remove(temp)
        return nil, write_error or close_error
    end
    local ok, rename_error = os.rename(temp, path)
    if ok then return true end
    -- The Windows CRT may reject replacement by rename. Keep the previous
    -- document recoverable until the new name has been installed.
    local backup = path .. '.bak'
    if utils.file_info(path) then
        os.remove(backup)
        ok, rename_error = os.rename(path, backup)
        if not ok then
            os.remove(temp)
            return nil, rename_error
        end
    end
    ok, rename_error = os.rename(temp, path)
    if not ok then
        os.rename(backup, path)
        os.remove(temp)
        return nil, rename_error
    end
    os.remove(backup)
    return true
end

local function valid_custom_id(id)
    return type(id) == 'string' and #id == 26 and id:match('^p%-%x+$') ~= nil
end

local function profile_file(id)
    return id == 'default' and 'hdr210.json' or ('hdr210-' .. id .. '.json')
end

function M.valid_port(port)
    return type(port) == 'number' and port >= 1024 and port <= 65535 and port % 1 == 0
end

local function valid_name(name)
    return type(name) == 'string' and #name <= 120 and name:find('%S') and not name:find('%c')
end

local function copy(source)
    local target = {}
    for key, value in pairs(source) do target[key] = value end
    return target
end

local builtin_order = bundled or {
    {id='default', name='显示器 SDR', name_en='Monitor SDR', peak=80},
}
local builtins = {}
local function builtin_values(preset)
    local values = copy(defaults or {})
    values.mapping_mode, values.peak = 'madvr', preset.peak
    for key, value in pairs(preset.overrides or {}) do values[key] = value end
    return values
end

for _, preset in ipairs(builtin_order) do
    if type(preset.id) == 'string' and preset.id:match('^[a-z][a-z0-9%-]*$') and
       not valid_custom_id(preset.id) and valid_name(preset.name) then
        builtins[preset.id] = preset
        local path = root .. profile_file(preset.id)
        if not utils.file_info(path) and not utils.file_info(path .. '.bak') then
            local ok, err = write(path, builtin_values(preset))
            if not ok then mp.msg.warn('Could not create HDR210 preset ' .. path .. ': ' .. tostring(err)) end
        end
    end
end

local stored = read(preferences_path) or {}
local settings = copy(stored)
settings.active_profile, settings.profiles = 'default', {}
settings.remote_enabled = stored.remote_enabled == true
settings.remote_port = M.valid_port(stored.remote_port) and stored.remote_port or 8766
if type(stored.profiles) == 'table' then
    for id, name in pairs(stored.profiles) do
        if valid_custom_id(id) and valid_name(name) then settings.profiles[id] = name end
    end
end
local stored_id = stored.active_profile
if type(stored_id) == 'string' and
   (builtins[stored_id] or (settings.profiles[stored_id] and read(root .. profile_file(stored_id)))) then
    settings.active_profile = stored_id
end

local function commit(next)
    local ok, err = write(preferences_path, next)
    if ok then settings = next end
    return ok, err
end

local function profile(id)
    local builtin = builtins[id]
    if builtin then
        local name, name_en = builtin.name, builtin.name_en or builtin.name
        for _, custom_name in pairs(settings.profiles) do
            local normalized = custom_name:lower()
            if normalized == name:lower() or normalized == name_en:lower() then
                name, name_en = name .. '（内置）', name_en .. ' (Built-in)'
                break
            end
        end
        return {id=id, name=name, name_en=name_en,
                filename=profile_file(id), default_peak=builtin.peak, default_overrides=builtin.overrides}
    end
    return {id=id, name=settings.profiles[id], filename=profile_file(id)}
end

function M.current()
    return profile(settings.active_profile)
end

function M.list()
    local custom = {}
    for id in pairs(settings.profiles) do
        custom[#custom + 1] = profile(id)
    end
    table.sort(custom, function(a, b)
        return a.name < b.name or (a.name == b.name and a.id < b.id)
    end)
    local result = {}
    for _, preset in ipairs(builtin_order) do
        if builtins[preset.id] then result[#result + 1] = profile(preset.id) end
    end
    for _, item in ipairs(custom) do result[#result + 1] = item end
    return result
end

local function read_profile(id)
    local data = read(root .. profile_file(id))
    if data then return data end
    if builtins[id] then return builtin_values(builtins[id]) end
end

function M.load()
    return read_profile(settings.active_profile) or {}
end

function M.save(values)
    local path = root .. M.current().filename
    local existing = read(path)
    if not existing and (utils.file_info(path) or utils.file_info(path .. '.bak')) then
        return nil, 'profile_unreadable'
    end
    existing = existing or M.load()
    for key, value in pairs(values) do existing[key] = value end
    local ok, err = write(path, existing)
    if not ok then return nil, err end
    return existing
end

function M.select(id)
    if type(id) ~= 'string' or not (builtins[id] or settings.profiles[id]) then
        return nil, 'unknown_profile'
    end
    local data = read_profile(id)
    if not data then return nil, 'profile_unreadable' end
    if id ~= settings.active_profile then
        local next = copy(settings)
        next.active_profile = id
        if not commit(next) then return nil, 'save_failed' end
    end
    return data
end

function M.create(id, name, values)
    if not valid_custom_id(id) or not valid_name(name) then
        return nil, 'invalid_profile'
    end
    name = name:match('^%s*(.-)%s*$')
    local normalized = name:lower()
    for _, preset in pairs(builtins) do
        if preset.name:lower() == normalized or (preset.name_en and preset.name_en:lower() == normalized) then
            return nil, 'duplicate_name'
        end
    end
    local count = 0
    for _, existing in pairs(settings.profiles) do
        count = count + 1
        if existing:lower() == normalized then return nil, 'duplicate_name' end
    end
    if count >= 31 then return nil, 'profile_limit' end
    if settings.profiles[id] or read(root .. profile_file(id)) then return nil, 'duplicate_profile' end
    local path = root .. profile_file(id)
    if not write(path, values) then return nil, 'save_failed' end
    local next = copy(settings)
    next.profiles = copy(settings.profiles)
    next.profiles[id], next.active_profile = name, id
    if not commit(next) then
        os.remove(path)
        return nil, 'save_failed'
    end
    return true
end

function M.remote_options()
    return settings.remote_enabled, settings.remote_port
end

function M.set_remote(enabled, port)
    local next = copy(settings)
    next.remote_enabled, next.remote_port = enabled, port
    return commit(next)
end

return M
