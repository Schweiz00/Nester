# Sahte yapay zekâ programı: Asistan sayfasını hesap ve ağ olmadan denemek için. Claude Code, Qwen Code, Codex ve opencode'un
# olay biçimlerini taklit eder, kendisine tanıtılan MCP sunucusunu (nester-cli mcp) gerçekten başlatır ve kullanır.
# Neşter'in senaryo kipinde NESTER_DENEME_AI="tür|python.exe|bu dosya" ile seçilir. İletideki sözcüklere göre davranır.
import json, os, re, subprocess, sys, time

args = sys.argv[1:]
if args[-1:] == ['models']:
    print('opencode/big-pickle\nopencode/deepseek-v4.1-flash-free\nopenrouter/anthropic/claude-opus-5.6\nopenrouter/deepseek/deepseek-v4-pro')
    sys.exit()
sys.stdin.reconfigure(encoding='utf-8')
sys.stdout.reconfigure(encoding='utf-8')
kind = 'opencode' if 'OPENCODE_CONFIG_CONTENT' in os.environ else 'codex' if 'exec' in args else 'qwen' if '--core-tools' in args else 'claude'


def after(name):
    return args[args.index(name) + 1] if name in args else None


def server():
    if kind == 'opencode':
        return json.loads(os.environ['OPENCODE_CONFIG_CONTENT'])['mcp']['nester']['command']
    if kind == 'codex':
        c = dict(a.split('=', 1) for a in args if a.startswith('mcp_servers.nester.'))
        return [json.loads(c['mcp_servers.nester.command'])] + json.loads(c['mcp_servers.nester.args'])
    s = json.load(open(after('--mcp-config'), encoding='utf-8'))['mcpServers']['nester']
    return [s['command']] + s['args']


def out(o):
    print(json.dumps(o, ensure_ascii=False), flush=True)


class Mcp:
    def __init__(self):
        self.p = subprocess.Popen(server(), stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.n = 0
        self.ask('initialize', {'protocolVersion': '2025-11-25', 'capabilities': {}, 'clientInfo': {'name': 'sahte', 'version': '1'}})

    def ask(self, method, params):
        self.n += 1
        self.p.stdin.write((json.dumps({'jsonrpc': '2.0', 'id': self.n, 'method': method, 'params': params}) + '\n').encode())
        self.p.stdin.flush()
        while True:
            m = json.loads(self.p.stdout.readline())
            if m.get('id') == self.n:
                return m['result']


session = after('--resume') or (after('-s') if kind == 'opencode' else args[-2] if 'resume' in args else None) or 'sahte-' + str(os.getpid())
mcp, calls = None, 0


def start():
    if kind in ('claude', 'qwen'):
        out({'type': 'system', 'subtype': 'init', 'session_id': session, 'model': 'sahte-model', 'mcp_servers': [{'name': 'nester', 'status': 'connected'}]})
    elif kind == 'codex':
        out({'type': 'thread.started', 'thread_id': session})
        out({'type': 'turn.started'})


def say(text):
    if kind in ('claude', 'qwen'):
        out({'type': 'stream_event', 'session_id': session, 'parent_tool_use_id': None, 'event': {'type': 'content_block_start', 'index': 0, 'content_block': {'type': 'text', 'text': ''}}})
        for part in re.findall(r'(?s).{1,12}', text):
            out({'type': 'stream_event', 'session_id': session, 'parent_tool_use_id': None, 'event': {'type': 'content_block_delta', 'index': 0, 'delta': {'type': 'text_delta', 'text': part}}})
            time.sleep(0.01)
        out({'type': 'assistant', 'session_id': session, 'parent_tool_use_id': None, 'message': {'role': 'assistant', 'content': [{'type': 'text', 'text': text}]}})
        out({'type': 'stream_event', 'session_id': session, 'parent_tool_use_id': None, 'event': {'type': 'content_block_stop', 'index': 0}})
    elif kind == 'codex':
        out({'type': 'item.completed', 'item': {'id': 'yazi', 'type': 'agent_message', 'text': text}})
    else:
        out({'type': 'text', 'sessionID': session, 'part': {'type': 'text', 'text': text}})


def tool(command):
    global mcp, calls
    mcp = mcp or Mcp()
    calls += 1
    id = f'cagri{calls}'
    if kind in ('claude', 'qwen'):
        out({'type': 'assistant', 'session_id': session, 'parent_tool_use_id': None, 'message': {'role': 'assistant', 'content': [{'type': 'tool_use', 'id': id, 'name': 'mcp__nester__nester', 'input': {'komut': command}}]}})
    elif kind == 'codex':
        out({'type': 'item.started', 'item': {'id': id, 'type': 'mcp_tool_call', 'server': 'nester', 'tool': 'nester', 'arguments': {'komut': command}, 'result': None, 'error': None, 'status': 'in_progress'}})
    r = mcp.ask('tools/call', {'name': 'nester', 'arguments': {'komut': command}})
    text = r['content'][0]['text']
    if kind in ('claude', 'qwen'):
        out({'type': 'user', 'session_id': session, 'parent_tool_use_id': None, 'message': {'role': 'user', 'content': [{'type': 'tool_result', 'tool_use_id': id, 'is_error': r['isError'], 'content': r['content']}]}})
    elif kind == 'codex':
        out({'type': 'item.completed', 'item': {'id': id, 'type': 'mcp_tool_call', 'server': 'nester', 'tool': 'nester', 'arguments': {'komut': command}, 'result': {'content': r['content']}, 'error': None, 'status': 'failed' if r['isError'] else 'completed'}})
    else:
        state = {'status': 'error', 'input': {'komut': command}, 'error': text} if r['isError'] else {'status': 'completed', 'input': {'komut': command}, 'output': text}
        out({'type': 'tool_use', 'sessionID': session, 'part': {'type': 'tool', 'callID': id, 'tool': 'nester_nester', 'state': state}})
    return text


def end(error=None):
    if kind in ('claude', 'qwen'):
        out({'type': 'result', 'subtype': 'success', 'is_error': bool(error), 'result': error or 'tamam', 'session_id': session, 'usage': {'input_tokens': 1200, 'cache_read_input_tokens': 9000, 'output_tokens': 340}})
    elif kind == 'codex':
        out({'type': 'turn.failed', 'error': {'message': error}} if error else {'type': 'turn.completed', 'usage': {'input_tokens': 10200, 'cached_input_tokens': 9000, 'output_tokens': 340}})
    else:
        out({'type': 'error', 'sessionID': session, 'error': {'name': 'APIError', 'data': {'message': error}}} if error else {'type': 'step_finish', 'sessionID': session, 'part': {'tokens': {'input': 1200, 'output': 340, 'reasoning': 0, 'cache': {'read': 9000, 'write': 0}}}})
    if mcp:
        mcp.p.stdin.close()
        mcp.p.wait(10)
    sys.exit(1 if error else 0)


prompt = sys.stdin.read()
print('bu satır JSON değil', flush=True)
start()
low = prompt.lower()
if 'giriş hatası' in low:
    end('Not logged in · Please run /login')
if 'süzgeç' in low:  # Claude Code hatayı önce yanıt gibi, sonra sonuç olarak yazar
    t = "API Error: Opus 5.6's safeguards flagged this message (https://www.anthropic.com/legal/aup).\n\nTry rephrasing the request in a new session or change your model.\n\nDetails: `[cyber]`"
    say(t)
    end(t)
if 'çök' in low:
    sys.stderr.write('beklenmeyen bir sorun oldu\n')
    sys.exit(3)
if 'sürdür' in low:
    say(f'Sohbet no: `{session}`')
    end()
m = re.search(r'komut: (.+)', prompt, re.S)
if m:
    t = tool(m.group(1).strip())
    say('Komut bitti.\n\n```\n' + t[:600] + '\n```')
    end()
if 'uzun' in low:
    say('Uzun bir işe başlıyorum.')
    tool('calistir 60')
    end()
say('Önce dosyaya genel bir bakış atıyorum.')
t = tool('ozet')
tool('incele main\nkod main 1-12\nfonksiyonlar 5')
tool('yok-boyle-komut')
address = re.search(r'ana fonksiyon: main ([0-9A-F]+)', t)
address = address.group(1) if address else '0'
say(f'''## Ne yapıyor

Bu program **küçük bir deneme**: `main` ({address}) önce şifreli bir metni çözüyor, sonra geçici klasöre bir dosya yazıp siliyor.

1. `sub_140001010` metni XOR ile açıyor; sonuç "merhaba"
2. Metni `CreateFileA` ve `WriteFile` ile dosyaya yazıyor
3. Kayıt defterinde **Run** anahtarını açıyor, ama bir şey yazmıyor

| Yer | Görevi | Güven |
|---|---|---|
| sub_140001010 | metni çözer | yüksek |
| sub_1400012C0 | küçük hesap | orta |
| __security_check_cookie | derleyicinin denetimi | kesin |

```c
int main(int argc, char** argv) {{
  sub_140001010(buffer, "7?(2;8;", 7);  // "merhaba"
}}
```

- Şüpheli bir ağ bağlantısı yok
- Emin olmadığım tek yer: 1400012C0 ne için hesap yapıyor

İstersen çalıştırıp gerçek değerlere bakabilirim.''')
end()
