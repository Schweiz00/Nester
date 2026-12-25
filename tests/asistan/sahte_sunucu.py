# Sahte model sunucusu: kurulu yapay zekâ programlarını (Claude Code, Qwen Code, opencode, Codex) hesap ve ağ olmadan denemek için.
# Yalnız bu bilgisayardan erişilir. İlk istekte nester aracını "ozet" ile çağırır, araç sonucu gelince onu özetleyen yazıyı verir.
# Kullanım: python sahte_sunucu.py KAPI GÜNLÜK   (gelen isteklerin özeti GÜNLÜK dosyasına yazılır)
import json, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

port, log = int(sys.argv[1]), sys.argv[2]
lock = threading.Lock()


def note(s):
    with lock, open(log, 'a', encoding='utf-8') as f:
        f.write(s + '\n')


def flat(c):
    return c if isinstance(c, str) else ''.join(x.get('text', '') for x in c or [] if isinstance(x, dict))


class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *a):
        pass

    def do_GET(self):
        self.reply(json.dumps({'object': 'list', 'data': [{'id': 'sahte', 'object': 'model'}]}))

    def reply(self, s, kind='application/json'):
        b = s.encode()
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_POST(self):
        r = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        with lock, open(log + '.tam', 'a', encoding='utf-8') as f:  # isteğin kendisi: gereksiz ne gidiyor görmek için
            f.write(json.dumps(r, ensure_ascii=False) + '\n')
        (self.answer_claude if '/messages' in self.path else self.answer_new if 'input' in r else self.answer_chat)(r)

    def answer_chat(self, r):
        m = r['messages']
        tools = [t['function']['name'] for t in r.get('tools', [])]
        system = sum(len(flat(x['content'])) for x in m if x['role'] == 'system')
        note(json.dumps({'yol': self.path, 'araçlar': tools, 'sistem': system, 'toplam': len(json.dumps(r, ensure_ascii=False)), 'son': m[-1]['role'], 'ileti': flat(m[-1].get('content'))[:300]}, ensure_ascii=False))
        name = next((t for t in tools if 'nester' in t), None)
        text, call = 'Merhaba', None
        if m[-1]['role'] == 'tool':
            text = 'Dosyaya baktım. ' + flat(m[-1]['content']).split('\n')[0]
        elif name:
            call = {'index': 0, 'id': 'cagri_1', 'type': 'function', 'function': {'name': name, 'arguments': json.dumps({'komut': 'ozet'})}}
        base = {'id': 'x1', 'object': 'chat.completion.chunk', 'created': 1, 'model': 'sahte'}
        parts = [{'role': 'assistant', 'content': ''}] + ([{'tool_calls': [call]}] if call else [{'content': w + ' '} for w in text.split(' ')])
        out = [dict(base, choices=[{'index': 0, 'delta': d, 'finish_reason': None}]) for d in parts]
        out.append(dict(base, choices=[{'index': 0, 'delta': {}, 'finish_reason': 'tool_calls' if call else 'stop'}]))
        out.append(dict(base, choices=[], usage={'prompt_tokens': 900, 'completion_tokens': 30, 'total_tokens': 930}))
        if not r.get('stream'):
            return self.reply(json.dumps(dict(base, object='chat.completion', choices=[{'index': 0, 'message': {'role': 'assistant', 'content': None if call else text, **({'tool_calls': [call]} if call else {})}, 'finish_reason': 'tool_calls' if call else 'stop'}], usage={'prompt_tokens': 900, 'completion_tokens': 30, 'total_tokens': 930})))
        self.reply(''.join('data: ' + json.dumps(o, ensure_ascii=False) + '\n\n' for o in out) + 'data: [DONE]\n\n', 'text/event-stream')

    def answer_claude(self, r):  # Claude Code'un konuştuğu biçim
        m, tools = r['messages'], [t.get('name') for t in r.get('tools', [])]
        last = m[-1]['content'] if isinstance(m[-1]['content'], list) else [{'type': 'text', 'text': m[-1]['content']}]
        done = next((x for x in last if x.get('type') == 'tool_result'), None)
        note(json.dumps({'yol': self.path, 'model': r.get('model'), 'düşünme': (r.get('output_config') or {}).get('effort'), 'araçlar': tools, 'sistem': len(flat(r.get('system') or '')), 'toplam': len(json.dumps(r, ensure_ascii=False)), 'ileti': (flat(done['content']) if done else flat(last))[:300]}, ensure_ascii=False))
        name = next((t for t in tools if t and 'nester' in t), None)
        if 'count_tokens' in self.path:
            return self.reply(json.dumps({'input_tokens': 900}))
        if name and not done:
            block, delta, stop = {'type': 'tool_use', 'id': f'toolu_{len(m)}', 'name': name, 'input': {}}, {'type': 'input_json_delta', 'partial_json': json.dumps({'komut': 'ozet'})}, 'tool_use'
        else:
            text = 'Dosyaya baktım. ' + flat(done['content']).split('\n')[0] if done else 'Merhaba'
            block, delta, stop = {'type': 'text', 'text': ''}, {'type': 'text_delta', 'text': text}, 'end_turn'
        ev = [{'type': 'message_start', 'message': {'id': 'msg_1', 'type': 'message', 'role': 'assistant', 'model': r.get('model'), 'content': [], 'stop_reason': None, 'stop_sequence': None, 'usage': {'input_tokens': 900, 'output_tokens': 1, 'cache_read_input_tokens': 100, 'cache_creation_input_tokens': 0}}},
              {'type': 'content_block_start', 'index': 0, 'content_block': block}, {'type': 'content_block_delta', 'index': 0, 'delta': delta}, {'type': 'content_block_stop', 'index': 0},
              {'type': 'message_delta', 'delta': {'stop_reason': stop, 'stop_sequence': None}, 'usage': {'output_tokens': 30}}, {'type': 'message_stop'}]
        self.reply(''.join('event: ' + e['type'] + '\ndata: ' + json.dumps(e, ensure_ascii=False) + '\n\n' for e in ev), 'text/event-stream')

    def answer_new(self, r):
        items = r['input'] if isinstance(r['input'], list) else []
        tools = []
        for t in r.get('tools', []):
            tools += [t.get('name', t['type']) + '/' + u['name'] for u in t['tools']] if t.get('type') == 'namespace' else [t.get('name', t.get('type'))]
        last = items[-1] if items else {}
        note(json.dumps({'yol': self.path, 'düşünme': (r.get('reasoning') or {}).get('effort'), 'araçlar': tools, 'sistem': len(r.get('instructions') or ''), 'toplam': len(json.dumps(r, ensure_ascii=False)), 'son': last.get('type'), 'ileti': (flat(last.get('content')) or flat(last.get('output')))[:300]}, ensure_ascii=False))
        name = next((t for t in tools if 'nester' in t), None)
        if last.get('type') == 'function_call_output':
            item = {'type': 'message', 'id': 'm1', 'role': 'assistant', 'content': [{'type': 'output_text', 'text': 'Dosyaya baktım. ' + flat(last['output'])[:120]}]}
        elif name:
            space, _, plain = name.rpartition('/')
            item = {'type': 'function_call', 'id': 'f1', 'call_id': 'cagri_1', 'name': plain, 'arguments': json.dumps({'komut': 'ozet'})}
            if space:
                item['namespace'] = space
        else:
            item = {'type': 'message', 'id': 'm1', 'role': 'assistant', 'content': [{'type': 'output_text', 'text': 'Merhaba'}]}
        usage = {'input_tokens': 900, 'input_tokens_details': {'cached_tokens': 100}, 'output_tokens': 30, 'output_tokens_details': {'reasoning_tokens': 0}, 'total_tokens': 930}
        ev = [{'type': 'response.created', 'response': {'id': 'r1'}}, {'type': 'response.output_item.done', 'output_index': 0, 'item': item}, {'type': 'response.completed', 'response': {'id': 'r1', 'usage': usage}}]
        self.reply(''.join('event: ' + e['type'] + '\ndata: ' + json.dumps(e, ensure_ascii=False) + '\n\n' for e in ev), 'text/event-stream')


ThreadingHTTPServer(('127.0.0.1', port), H).serve_forever()
