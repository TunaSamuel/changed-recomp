// Ruby source injected before Main in a temporary trace copy of the original
// game's Scripts.rvdata. It does nothing unless whiteout_trace/request.txt
// exists and is written for Ruby 1.8 (the RGSS2 interpreter).
#pragma once

static const char *kParityTraceRuby = R"WOUTRUBY(
# Whiteout parity tracer. Runs only in a temporary trace copy of the game.
class WoutTrace
  def initialize(cfg)
    @cfg = cfg
    @active = true
    @finished = false
    @triggered = false
    @map_starts = 0
    @frames = 0
    @frame_limit = (cfg["frames"] || "60").to_i
    @frame_limit = 1 if @frame_limit < 1
    @mode = cfg["mode"] || "load"
    @file = nil
    @last_line = nil
    @last_map = -1
    @stop_requested = false
    @mapinfos = nil
  end

  def request_stop
    @stop_requested = true
  end

  def active?
    @active && !@finished
  end

  def need_trigger?
    @active && !@triggered
  end

  def open_file
    return if @file
    begin
      @file = File.open("whiteout_trace/original_trace.jsonl", "wb")
    rescue Exception
      @file = nil
    end
  end

  def close_file
    if @file
      begin
        @file.flush
        @file.close
      rescue Exception
      end
      @file = nil
    end
  end

  def str_bytesize(s)
    s.respond_to?(:bytesize) ? s.bytesize : s.size
  end

  def byte_at(s, i)
    if s.respond_to?(:getbyte)
      s.getbyte(i)
    else
      b = s[i]
      b = b[0] if b.is_a?(String)
      b
    end
  end

  def binary_string(s)
    if s.respond_to?(:force_encoding)
      s.dup.force_encoding("BINARY")
    else
      s.dup
    end
  end

  def byte_slice(s, n)
    if s.respond_to?(:byteslice)
      s.byteslice(0, n)
    else
      s[0, n]
    end
  end

  def bytes_to_bin(arr)
    out = binary_string("")
    arr.each { |b| out << b.chr }
    out
  end

  def bin_replace(s, pat, rep)
    plen = str_bytesize(pat)
    return s if plen == 0
    len = str_bytesize(s)
    out = binary_string("")
    i = 0
    while i < len
      matched = false
      if i + plen <= len
        k = 0
        while k < plen && byte_at(s, i + k) == byte_at(pat, k)
          k += 1
        end
        matched = true if k == plen
      end
      if matched
        out << rep
        i += plen
      else
        out << byte_at(s, i).chr
        i += 1
      end
    end
    out
  end

  def esc(s)
    s = binary_string(s.to_s)
    out = binary_string("\"")
    i = 0
    len = str_bytesize(s)
    while i < len
      b = byte_at(s, i)
      if b == 34
        out << "\\\""
      elsif b == 92
        out << "\\\\"
      elsif b == 10
        out << "\\n"
      elsif b == 13
        out << "\\r"
      elsif b == 9
        out << "\\t"
      elsif b < 32
        out << sprintf("\\u%04x", b)
      else
        out << b.chr
      end
      i += 1
    end
    out << "\""
    out
  end

  def bool(v)
    v ? "true" : "false"
  end

  def json_value(v, depth = 0)
    return "null" if depth > 8
    if v.is_a?(TrueClass)
      "true"
    elsif v.is_a?(FalseClass)
      "false"
    elsif v.nil?
      "null"
    elsif v.is_a?(String)
      esc(v)
    elsif v.is_a?(Array)
      "[" + v.collect { |x| json_value(x, depth + 1) }.join(",") + "]"
    elsif v.is_a?(Hash)
      parts = []
      v.each do |hk, hv|
        ks = ""
        begin
          if hk.is_a?(String) || hk.is_a?(Symbol) || hk.is_a?(Numeric) || hk.is_a?(TrueClass) || hk.is_a?(FalseClass)
            ks = esc(hk.to_s)
          else
            ks = esc(json_value(hk, depth + 1))
          end
        rescue Exception
          ks = esc(hk.to_s)
        end
        parts << (ks + ":" + json_value(hv, depth + 1))
      end
      "{" + parts.join(",") + "}"
    elsif v.is_a?(Numeric)
      if v.is_a?(Float)
        v.to_s
      else
        v.to_i.to_s
      end
    elsif defined?(Tone) && v.is_a?(Tone)
      vals = [0, 0, 0, 0]
      begin
        vals = [v.red, v.green, v.blue, v.gray]
      rescue Exception
        vals = [0, 0, 0, 0]
      end
      "{\"__Tone\":[" + vals.collect { |x| json_value(x, depth + 1) }.join(",") + "]}"
    elsif defined?(Color) && v.is_a?(Color)
      vals = [0, 0, 0, 0]
      begin
        vals = [v.red, v.green, v.blue, v.alpha]
      rescue Exception
        vals = [0, 0, 0, 0]
      end
      "{\"__Color\":[" + vals.collect { |x| json_value(x, depth + 1) }.join(",") + "]}"
    else
      ivs = []
      begin
        ivs = v.instance_variables
        ivs = ivs.sort { |a, b| a.to_s <=> b.to_s }
      rescue Exception
        ivs = []
      end
      cls = ""
      begin
        cls = v.class.to_s
      rescue Exception
        cls = ""
      end
      s = "{\"__class\":" + esc(cls)
      ivs.each do |name|
        val = nil
        begin
          val = v.instance_variable_get(name)
        rescue Exception
          val = nil
        end
        s << "," << esc(name.to_s) << ":" << json_value(val, depth + 1)
      end
      s << "}"
      s
    end
  end

  def iv(obj, name, default = nil)
    begin
      v = obj.instance_variable_get(name)
      return v.nil? ? default : v
    rescue Exception
      return default
    end
  end

  def num(v, default = 0)
    return default if v == nil
    begin
      return v.to_i
    rescue Exception
      return default
    end
  end

  def write_line(line)
    return unless @file
    begin
      @file.write(line + "\n")
      @file.flush
    rescue Exception
    end
  end

  def map_name(map_id)
    begin
      @mapinfos = load_data("Data/MapInfos.rvdata") if @mapinfos == nil
      info = @mapinfos[map_id]
      return (info && info.name) ? info.name.to_s : ""
    rescue Exception
      return ""
    end
  end

  def trace_map_line(map_id, width, height)
    write_line("{\"type\":\"map\",\"frame\":" + num(Graphics.frame_count).to_s +
               ",\"map\":" + num(map_id).to_s +
               ",\"name\":" + esc(map_name(map_id)) +
               ",\"width\":" + num(width).to_s +
               ",\"height\":" + num(height).to_s + "}")
  end

  def on_map_setup(map)
    return unless @active
    map_id = num(iv(map, :@map_id, 0))
    w = 0
    h = 0
    begin
      w = map.width.to_i
      h = map.height.to_i
    rescue Exception
    end
    @last_map = map_id
    trace_map_line(map_id, w, h)
  end

  def on_map_start
    return unless @active && !@finished
    @map_starts += 1
    if @map_starts == 1
      if $game_map
        mid = num($game_map.map_id)
        if @last_map != mid
          @last_map = mid
          w = 0
          h = 0
          begin
            w = $game_map.width.to_i
            h = $game_map.height.to_i
          rescue Exception
          end
          trace_map_line(mid, w, h)
        end
      end
      write_snapshot(@mode == "new" ? "start" : "load")
    end
  end

  def finish_capture
    return if @finished
    @finished = true
    write_snapshot("end")
    close_file
  end

  def on_map_update
    return unless @active && !@finished
    return if @map_starts < 1
    if @stop_requested
      finish_capture
      $scene = nil
      return
    end
    @frames += 1
    if @frames >= @frame_limit
      finish_capture
      $scene = nil
    end
  end

  def player_json(p)
    s = "{"
    s << "\"x\":" + num(p.x).to_s
    s << ",\"y\":" + num(p.y).to_s
    s << ",\"dir\":" + num(p.direction).to_s
    s << ",\"real_x\":" + num(p.real_x).to_s
    s << ",\"real_y\":" + num(p.real_y).to_s
    s << ",\"pattern\":" + num(p.pattern).to_s
    s << ",\"move_speed\":" + num(iv(p, :@move_speed, 4)).to_s
    s << ",\"move_frequency\":" + num(iv(p, :@move_frequency, 6)).to_s
    s << ",\"through\":" + bool(p.through)
    s << ",\"direction_fix\":" + bool(iv(p, :@direction_fix, false))
    s << ",\"character_name\":" + esc(p.character_name)
    s << ",\"character_index\":" + num(p.character_index).to_s
    s << ",\"transparent\":" + bool(p.transparent)
    s << ",\"opacity\":" + num(p.opacity).to_s
    s << ",\"priority_type\":" + num(p.priority_type).to_s
    s << ",\"tile_id\":" + num(p.tile_id).to_s
    s << "}"
    s
  end

  def event_json(e)
    page = iv(e, :@page, nil)
    evdef = iv(e, :@event, nil)
    page_index = -1
    if page && evdef
      begin
        idx = evdef.pages.index(page)
        page_index = idx ? idx.to_i : -1
      rescue Exception
        page_index = -1
      end
    end
    s = "{"
    s << "\"id\":" + num(e.id).to_s
    s << ",\"x\":" + num(e.x).to_s
    s << ",\"y\":" + num(e.y).to_s
    s << ",\"dir\":" + num(e.direction).to_s
    s << ",\"real_x\":" + num(e.real_x).to_s
    s << ",\"real_y\":" + num(e.real_y).to_s
    s << ",\"pattern\":" + num(e.pattern).to_s
    s << ",\"move_speed\":" + num(iv(e, :@move_speed, 4)).to_s
    s << ",\"move_frequency\":" + num(iv(e, :@move_frequency, 6)).to_s
    s << ",\"move_type\":" + num(iv(e, :@move_type, 0)).to_s
    s << ",\"page\":" + page_index.to_s
    s << ",\"trigger\":" + num(iv(e, :@trigger, 0)).to_s
    s << ",\"locked\":" + bool(iv(e, :@locked, false))
    s << ",\"erased\":" + bool(iv(e, :@erased, false))
    s << ",\"through\":" + bool(iv(e, :@through, false))
    s << ",\"direction_fix\":" + bool(iv(e, :@direction_fix, false))
    s << ",\"priority_type\":" + num(iv(e, :@priority_type, 1)).to_s
    s << ",\"tile_id\":" + num(iv(e, :@tile_id, 0)).to_s
    s << ",\"character_name\":" + esc(iv(e, :@character_name, ""))
    s << ",\"character_index\":" + num(iv(e, :@character_index, 0)).to_s
    s << ",\"transparent\":" + bool(iv(e, :@transparent, false))
    s << ",\"opacity\":" + num(iv(e, :@opacity, 255)).to_s
    s << "}"
    s
  end

  def write_snapshot(phase)
    return unless @file
    begin
      map = $game_map
      map_id = 0
      map_id = num(map.map_id) if map
      name = map_name(map_id)
      w = 0
      h = 0
      dx = 0
      dy = 0
      if map
        begin
          w = map.width.to_i
          h = map.height.to_i
        rescue Exception
        end
        begin
          dx = num(map.display_x)
          dy = num(map.display_y)
        rescue Exception
        end
      end
      p = $game_player
      pj = p ? player_json(p) : "{}"
      party = []
      gold = 0
      steps = 0
      begin
        party = $game_party.members.collect { |a| a.id.to_i }
        gold = $game_party.gold.to_i
        steps = $game_party.steps.to_i
      rescue Exception
      end
      save_count = 0
      version_id = 0
      begin
        save_count = $game_system.save_count.to_i
        version_id = $game_system.version_id.to_i
      rescue Exception
      end
      switches = []
      begin
        data = $game_switches.instance_variable_get(:@data)
        if data
          for i in 1...data.size
            switches << i if data[i] == true
          end
        end
      rescue Exception
      end
      variables = []
      begin
        data = $game_variables.instance_variable_get(:@data)
        if data
          for i in 1...data.size
            v = data[i]
            if !v.nil? && v.is_a?(Numeric) && v != 0
              ivv = v.to_i
              variables << [i, ivv] if ivv != 0
            end
          end
        end
      rescue Exception
      end
      selfs = []
      begin
        data = $game_self_switches.instance_variable_get(:@data)
        if data
          data.each do |k, v|
            next unless v.is_a?(TrueClass)
            next unless k.is_a?(Array) && k.size >= 3
            selfs << (k[0].to_i.to_s + "/" + k[1].to_i.to_s + "/" + k[2].to_s)
          end
        end
      rescue Exception
      end
      selfs.sort!
      bgm_name = ""
      bgm_vol = 100
      bgm_pitch = 100
      begin
        a = RPG::BGM::last
        if a
          bgm_name = a.name.to_s
          bgm_vol = a.volume.to_i
          bgm_pitch = a.pitch.to_i
        end
      rescue Exception
      end
      bgs_name = ""
      bgs_vol = 100
      bgs_pitch = 100
      begin
        a = RPG::BGS::last
        if a
          bgs_name = a.name.to_s
          bgs_vol = a.volume.to_i
          bgs_pitch = a.pitch.to_i
        end
      rescue Exception
      end
      ij = "{}"
      begin
        ip = map ? map.interpreter : nil
        if ip
          running = false
          begin
            running = ip.running? ? true : false
          rescue Exception
            running = false
          end
          list = iv(ip, :@list, nil)
          lsize = list ? list.size.to_i : 0
          br = []
          begin
            b = iv(ip, :@branch, nil)
            if b
              b.each do |bk, bv|
                if bv.is_a?(TrueClass)
                  bn = 1
                elsif bv.is_a?(FalseClass)
                  bn = 0
                elsif bv.is_a?(Numeric)
                  bn = bv.to_i
                else
                  bn = 0
                end
                br << [bk.to_i, bn]
              end
              br.sort! { |a1, a2| a1[0] <=> a2[0] }
            end
          rescue Exception
          end
          ij = "{\"running\":" + bool(running) +
               ",\"map_id\":" + num(iv(ip, :@map_id, 0)).to_s +
               ",\"event_id\":" + num(iv(ip, :@event_id, 0)).to_s +
               ",\"original_event_id\":" + num(iv(ip, :@original_event_id, 0)).to_s +
               ",\"index\":" + num(iv(ip, :@index, 0)).to_s +
               ",\"wait_count\":" + num(iv(ip, :@wait_count, 0)).to_s +
               ",\"list_size\":" + lsize.to_s +
               ",\"depth\":" + num(iv(ip, :@depth, 0)).to_s +
               ",\"message_waiting\":" + bool(iv(ip, :@message_waiting, false)) +
               ",\"branch\":[" + br.collect { |x| "[" + x[0].to_s + "," + x[1].to_s + "]" }.join(",") + "]}"
        end
      rescue Exception
      end
      events = []
      begin
        evs = map ? map.events : nil
        if evs
          evs.keys.sort.each do |eid|
            e = evs[eid]
            events << event_json(e) if e
          end
        end
      rescue Exception
      end
      line = "{\"type\":\"snapshot\",\"phase\":" + esc(phase)
      line << ",\"frame\":" + num(Graphics.frame_count).to_s
      line << ",\"map\":" + map_id.to_s
      line << ",\"map_name\":" + esc(name)
      line << ",\"width\":" + w.to_s + ",\"height\":" + h.to_s
      line << ",\"display_x\":" + dx.to_s + ",\"display_y\":" + dy.to_s
      line << ",\"player\":" + pj
      line << ",\"party\":[" + party.collect { |v| v.to_i.to_s }.join(",") + "]"
      line << ",\"gold\":" + gold.to_s + ",\"steps\":" + steps.to_s
      line << ",\"save_count\":" + save_count.to_s + ",\"version_id\":" + version_id.to_s
      line << ",\"switches\":[" + switches.collect { |v| v.to_i.to_s }.join(",") + "]"
      line << ",\"variables\":[" + variables.collect { |x| "[" + x[0].to_i.to_s + "," + x[1].to_i.to_s + "]" }.join(",") + "]"
      line << ",\"self_switches\":[" + selfs.collect { |x| esc(x) }.join(",") + "]"
      line << ",\"bgm\":{\"name\":" + esc(bgm_name) + ",\"volume\":" + bgm_vol.to_s + ",\"pitch\":" + bgm_pitch.to_s + "}"
      line << ",\"bgs\":{\"name\":" + esc(bgs_name) + ",\"volume\":" + bgs_vol.to_s + ",\"pitch\":" + bgs_pitch.to_s + "}"
      line << ",\"interp\":" + ij
      line << ",\"events\":[" + events.join(",") + "]}"
      write_line(line)
    rescue Exception => e
      msg = ""
      begin
        msg = e.class.to_s + ": " + e.message.to_s
      rescue Exception
        msg = "snapshot error"
      end
      write_line("{\"type\":\"error\",\"where\":" + esc("snapshot:" + phase) + ",\"message\":" + esc(msg) + "}")
    end
  end

  def read_num(src, i)
    len = str_bytesize(src)
    val = 0
    any = false
    while i + 1 < len
      b = byte_at(src, i + 1)
      break unless b >= 48 && b <= 57
      i += 1
      val = val * 10 + (b - 48)
      any = true
    end
    [any ? val : 0, i, any]
  end

  def format_text(t)
    src = binary_string(t.to_s)
    out = binary_string("")
    i = 0
    len = str_bytesize(src)
    while i < len
      b = byte_at(src, i)
      if b != 92 || i + 1 >= len
        out << b.chr
        i += 1
        next
      end
      i += 1
      c = byte_at(src, i).chr
      if c == "V"
        r = read_num(src, i)
        i = r[1]
        id = r[0]
        val = 0
        begin
          val = $game_variables[id]
          val = 0 if val == nil
        rescue Exception
          val = 0
        end
        out << val.to_s
      elsif c == "N"
        r = read_num(src, i)
        i = r[1]
        id = r[0]
        name = ""
        begin
          a = $game_actors[id]
          name = a.name.to_s if a
        rescue Exception
          name = ""
        end
        out << binary_string(name)
      elsif c == "G"
        g = 0
        begin
          g = $game_party.gold
          g = 0 if g == nil
        rescue Exception
          g = 0
        end
        out << g.to_s
      elsif c == "C" || c == "I" || c == "S" || c == "Z" || c == "K"
        if i + 1 < len && byte_at(src, i + 1) == 91
          i += 1
          while i + 1 < len && byte_at(src, i) != 93
            i += 1
          end
        else
          r = read_num(src, i)
          i = r[1]
        end
      elsif c == "\n" || c == "\r"
        out << " "
      else
        # drop unknown control codes
      end
      i += 1
    end
    begin
      pname = $game_actors[1] ? $game_actors[1].name.to_s : ""
    rescue Exception
      pname = ""
    end
    if pname != nil && pname != ""
      pname_b = binary_string(pname)
      if pname != "Colin"
        out = bin_replace(out, binary_string("Colin"), pname_b)
      end
      out = bin_replace(out, bytes_to_bin([230, 159, 175, 230, 158, 151]), pname_b)
    end
    out
  end

  def trace_command(cmd, event_id, depth)
    return unless @active && @file
    map_id = 0
    begin
      map_id = $game_map.map_id.to_i
    rescue Exception
    end
    params = cmd.parameters || []
    pj = "[" + params.collect { |x| json_value(x) }.join(",") + "]"
    write_line("{\"type\":\"cmd\",\"frame\":" + num(Graphics.frame_count).to_s +
               ",\"map\":" + map_id.to_s +
               ",\"event\":" + num(event_id).to_s +
               ",\"depth\":" + num(depth).to_s +
               ",\"code\":" + num(cmd.code).to_s +
               ",\"indent\":" + num(cmd.indent).to_s +
               ",\"params\":" + pj + "}")
  end

  def trace_text(raw)
    return unless @active && @file
    text = format_text(raw)
    @last_line = text
    map_id = 0
    begin
      map_id = $game_map.map_id.to_i
    rescue Exception
    end
    write_line("{\"type\":\"text\",\"frame\":" + num(Graphics.frame_count).to_s +
               ",\"map\":" + map_id.to_s + ",\"text\":" + esc(text) + "}")
  end

  def trace_choice(options, answer)
    return unless @active && @file
    opts = []
    (options || []).each do |o|
      s = o.to_s
      opts << s
      @last_line = "  [" + opts.size.to_s + "] " + s
    end
    map_id = 0
    begin
      map_id = $game_map.map_id.to_i
    rescue Exception
    end
    write_line("{\"type\":\"choice\",\"frame\":" + num(Graphics.frame_count).to_s +
               ",\"map\":" + map_id.to_s + ",\"options\":[" +
               opts.collect { |x| esc(x) }.join(",") +
               "],\"answer\":" + num(answer).to_s + "}")
  end

  def trace_script(raw)
    return unless @active && @file
    code = raw.to_s
    while str_bytesize(code) > 0
      len = str_bytesize(code)
      b = byte_at(code, len - 1)
      break unless b == 10 || b == 32
      code = byte_slice(code, len - 1)
    end
    line = "[script] " + code
    if @last_line != line
      @last_line = line
      map_id = 0
      begin
        map_id = $game_map.map_id.to_i
      rescue Exception
      end
      write_line("{\"type\":\"script\",\"frame\":" + num(Graphics.frame_count).to_s +
                 ",\"map\":" + map_id.to_s + ",\"code\":" + esc(code) + "}")
    end
  end

  def error(where, e)
    @error_count = (@error_count || 0) + 1
    return if @error_count > 5
    msg = ""
    begin
      msg = e.class.to_s + ": " + e.message.to_s
    rescue Exception
      msg = "error"
    end
    write_line("{\"type\":\"error\",\"where\":" + esc(where) + ",\"message\":" + esc(msg) + "}")
  end

  def trigger_title(scene)
    return if @triggered
    @triggered = true
    begin
      open_file
      if @mode == "new"
        scene.command_new_game
      else
        $game_map.interpreter.load_game(0)
      end
    rescue Exception => e
      open_file
      error("trigger", e)
      @finished = true
      close_file
      $scene = nil
    end
  end
end

class Game_Interpreter
  alias wout_orig_execute_command execute_command

  def wout_command_101
    return false if $game_message.busy
    @index += 1
    texts = []
    while @index < @list.size && @list[@index].code == 401
      texts << @list[@index].parameters[0]
      @index += 1
    end
    begin
      texts.each { |t| $wout.trace_text(t) }
    rescue Exception => wout_err
      $wout.error("text", wout_err)
    end
    if @index < @list.size && @list[@index].code == 102
      ch = @list[@index]
      opts = ch.parameters[0] || []
      begin
        $wout.trace_choice(opts, 0)
      rescue Exception => wout_err
        $wout.error("choice", wout_err)
      end
      @branch[ch.indent] = 0
      return true
    elsif @index < @list.size && @list[@index].code == 103
      nc = @list[@index]
      begin
        $wout.trace_choice([], 0)
      rescue Exception => wout_err
        $wout.error("choice", wout_err)
      end
      vid = nc.parameters[0].to_i
      $game_variables[vid] = 0
      return true
    end
    @index -= 1
    return true
  end

  def wout_command_102
    opts = (@params && @params[0]) ? @params[0] : []
    begin
      $wout.trace_choice(opts, 0)
    rescue Exception => wout_err
      $wout.error("choice", wout_err)
    end
    @branch[@indent] = 0
    return true
  end

  def wout_command_103
    begin
      $wout.trace_choice([], 0)
    rescue Exception => wout_err
      $wout.error("choice", wout_err)
    end
    vid = @params ? @params[0].to_i : 0
    $game_variables[vid] = 0
    return true
  end

  def wout_command_352
    # Timing's command_352 erases the fast-forward/normal-speed helper
    # pictures before opening the save screen; mirror that, but skip the
    # save UI like Whiteout's headless runner does.
    begin
      sc = screen
      if sc && sc.pictures
        p8 = defined?($picNumSpeed) && $picNumSpeed ? $picNumSpeed.to_i : 8
        p10 = defined?($picNumSkip) && $picNumSkip ? $picNumSkip.to_i : 10
        sc.pictures[p8].erase if p8 >= 0 && p8 < sc.pictures.size && sc.pictures[p8]
        sc.pictures[p10].erase if p10 >= 0 && p10 < sc.pictures.size && sc.pictures[p10]
      end
    rescue Exception
    end
    @index += 1
    return false
  end

  def wout_command_354
    # Run the game's own command_354 so Timing's title-easter-egg branch
    # (switch 326, wait 40 frames) works exactly as in the original.
    egg = false
    res = false
    begin
      res = command_354
      egg = (res == true && @wait_count.to_i > 0)
    rescue Exception
      egg = false
    end
    return true if egg
    # Normal return-to-title branch: stop the trace after this frame like
    # Whiteout's headless runner (do not open the title scene).
    begin
      $game_temp.next_scene = nil if $game_temp
    rescue Exception
    end
    begin
      ev = $game_map.events[@event_id] if @event_id && @event_id > 0
      ev.unlock if ev && ev.respond_to?(:unlock)
    rescue Exception
    end
    @list = nil
    $wout.request_stop if $wout
    return false
  end

  def execute_command
    if $wout && $wout.active? && @list && @index < @list.size - 1
      cmd = @list[@index]
      begin
        $wout.trace_command(cmd, @event_id, @depth)
        if cmd.code == 355
          code = cmd.parameters[0].to_s
          k = @index + 1
          while k < @list.size && @list[k].code == 655
            code = code + "\n" + @list[k].parameters[0].to_s
            k += 1
          end
          $wout.trace_script(code)
        end
      rescue Exception => wout_err
        $wout.error("command", wout_err)
      end
      @params = cmd.parameters
      @indent = cmd.indent
      if cmd.code == 101 && self == $game_map.interpreter
        $isNotMovable = true
      end
      case cmd.code
      when 101
        return wout_command_101
      when 102
        return wout_command_102
      when 103
        return wout_command_103
      when 352
        return wout_command_352
      when 354
        return wout_command_354
      end
    end
    return wout_orig_execute_command
  end
end

class Game_Map
  alias wout_orig_setup setup

  def setup(map_id)
    wout_orig_setup(map_id)
    begin
      $wout.on_map_setup(self) if $wout
    rescue Exception => wout_err
      $wout.error("map_setup", wout_err) if $wout
    end
  end
end

class Scene_Title
  alias wout_orig_update update

  def update
    if $wout && $wout.need_trigger?
      $wout.trigger_title(self)
      return
    end
    wout_orig_update
  end
end

class Scene_Map
  alias wout_orig_start start

  def start
    wout_orig_start
    begin
      $wout.on_map_start if $wout
    rescue Exception => wout_err
      $wout.error("map_start", wout_err) if $wout
    end
  end

  alias wout_orig_perform_transition perform_transition

  def perform_transition
    # The trace harness counts Scene_Map#update calls on both sides. The
    # normal fade-in calls update_basic (map updates) without Scene_Map#update,
    # so skip it only while tracing to keep the update count matched.
    return if $wout && $wout.active?
    wout_orig_perform_transition
  end

  alias wout_orig_update update

  def update
    wout_orig_update
    begin
      $wout.on_map_update if $wout
    rescue Exception => wout_err
      $wout.error("map_update", wout_err) if $wout
    end
  end
end

begin
  if FileTest.exist?("whiteout_trace/request.txt")
    wout_cfg = {}
    File.open("whiteout_trace/request.txt", "rb") do |wout_f|
      while wout_line = wout_f.gets
        wout_line = wout_line.strip
        next if wout_line.size == 0 || wout_line[0, 1] == "#"
        wout_pos = wout_line.index("=")
        if wout_pos
          wout_k = wout_line[0, wout_pos].strip
          wout_v = wout_line[(wout_pos + 1)..-1].to_s.strip
          wout_cfg[wout_k] = wout_v
        end
      end
    end
    $wout = WoutTrace.new(wout_cfg)
    srand(12345)
  end
rescue Exception => wout_e
  $wout = nil
end
)WOUTRUBY";
