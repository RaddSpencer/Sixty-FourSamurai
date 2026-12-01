# Builds the Moves page's lists (tools/data/movelist_<game>.ini) from the command lists at
# samuraispirits-command.qrac.jp (サムコマ): every character's moves with their kind (the page's groups), inputs,
# height and whether they cancel, follow-ups nested, and the games' common actions as [common].
#
#   python tools/qrac_movelist.py CACHE_DIR [--fetch] [--names OLD.ini] [--out DIR] [--game GAME]
#
# CACHE_DIR keeps the downloaded pages (work/qrac); --fetch downloads the ones missing (a second apart). English
# move names aren't on the site: --names takes them from a list already filled in (matched by the Japanese name),
# else a move's English name is left empty and the Japanese one is shown. Japanese notes the tables below don't
# know are kept in Japanese.
import html, html.parser, os, re, sys, time, unicodedata, urllib.request

SITE = 'https://samuraispirits-command.qrac.jp'
GAMES = {   # site folder -> (our game, title)
    'asura': ('sams64_2', 'Samurai Shodown 64: Warriors Rage'),
    'poly': ('sams64', 'Samurai Shodown 64'),
}
SLUGS = [   # site slug, English name, Warriors Rage id (Slash; Bust is +0x10 unless given)
    ('haoumaru', 'Haohmaru', 0x00), ('nakoruru', 'Nakoruru', 0x01), ('genjuro', 'Kibagami Genjuro', 0x02),
    ('ukyo', 'Tachibana Ukyo', 0x03), ('galford', 'Galford', 0x04), ('hanzo', 'Hattori Hanzo', 0x05),
    ('kazuki', 'Kazama Kazuki', 0x06), ('sougetsu', 'Kazama Sogetsu', 0x07), ('hanma', 'Yagyu Hanma', 0x08),
    ('shiki', 'Shiki', 0x09), ('rimururu', 'Rimururu', 0x0A), ('asura', 'Asura', 0x20), ('morosumi', 'Morozumi Taizan', 0x21),
    ('kuroko', 'Kuroko', None),
]
WR_BUST = {'asura': 0x22, 'morosumi': 0x23}
STYLES = [('shura', 'Slash', '修羅'), ('rasetsu', 'Bust', '羅刹')]

KIND = {'通常技': 'normal', '固有技': 'command', '必殺技': 'special', '秘奥義': 'super'}
GROUP_EN = {'コンビネーション技': 'Combinations', 'S・C・S': 'S.C.S. (Samurai Combination System)', 'システム': 'System',
            '水皇技': 'Water arts', '炎皇技': 'Fire arts', 'ボタン説明': 'Buttons', '共通動作': 'Common actions',
            'S・C・S（共通）': 'S.C.S. (Samurai Combination System)'}

DIRS = {'↙': '1', '↓': '2', '↘': '3', '←': '4', 'N': '5', '→': '6', '↖': '7', '↑': '8', '↗': '9'}
# Conditions written in an input: a tag or icon of ours, or "English" for a {English|日本語} chip.
COND = {
    '屈': '{crouch}', '近': '&close;', '遠': '{far}', '近屈': '&close; {crouch}', '遠屈': '{far} {crouch}', '立': '{Standing|立}',
    '空中で': '&air;', '（空中も可）': '{also in the air|空中も可}', '背面': '{turned}', '（背面）': '{turned}',
    '（背面）屈': '{turned} {crouch}', '（背面）起き上がり時': '{turned} {On wake-up|起き上がり時}',
    '相手の背後から': '{back}', '相手の背後で': '{back}', '与ダウン時': '{down}', '与ダウン時に': '{down}',
    'ダッシュ中に': '{run}', 'ヒット後': '{hit}', '・ヒット後': ', {hit}', '怒時': '{rage}',
    '上方向': '{Up|上方向}', '下方向': '{Down|下方向}', '未入力': '{No input|未入力}', 'そのまま': '{Then|そのまま}',
    'そのままボタン継続押し': '{Keep holding the button|そのままボタン継続押し}', 'レバー入力（8方向対応）': '{Any direction|レバー入力（8方向）}',
    'レバー左右': '{Left or right|レバー左右}', '体力1割以下で': '{Below 10% health|体力1割以下}',
    '水ストック時 被吹っ飛び中に': '{Water stocked, while knocked flying|水ストック時 被吹っ飛び中}',
    '炎ストック時 被吹っ飛び中に': '{Fire stocked, while knocked flying|炎ストック時 被吹っ飛び中}',
    '被吹っ飛び中に': '{While knocked flying|被吹っ飛び中}', '浮遊中に': '{While floating|浮遊中}', '（浮遊）': '{Floating|浮遊}',
    '狂覚醒中に': '{While awakened|狂覚醒中}', '狂覚醒中に移動': '{Move while awakened|狂覚醒中に移動}', '覚醒中に': '{While awakened|覚醒中}',
    '玉あり時に': '{With the orb|玉あり時}', '玉なし時に': '{Without the orb|玉なし時}', '相手が屈時に': '{Opponent crouching|相手が屈時}',
    '継続押し': '{hold}', '）継続押し': ') {hold}', '被ダメージ中に': '{While being hit|被ダメージ中}', '起き上がり時': '{On wake-up|起き上がり時}',
    '酒瓶が割れた状態で': '{Sake jar broken|酒瓶が割れた状態}', '（狼乗）': '{On the wolf|狼乗}', '（狼乗）空中で': '{On the wolf|狼乗} &air;',
    '（狼乗・背面）': '{On the wolf|狼乗} {turned}', '（連打可能）': '{Mash|連打可能}', '（鷹掴）': '{Holding the hawk|鷹掴}',
    '中に': '{then|中に}', '投げられ直後に': '{Right after being thrown|投げられ直後に}', '継続': '{held|継続}',
    '着地時': '{On landing|着地時}', '着地時に必殺技コマンド': "{A special move's command as you land|着地時に必殺技コマンド}",
    '被ガード時に対応技コマンド': "{A guard-cancel move's command as you block|被ガード時に対応技コマンド}",
    '攻撃を受ける直前に': '{Just before being hit|攻撃を受ける直前に}', '被ダウン直前に': '{Just before hitting the ground|被ダウン直前に}',
    '被ダウン時': '{When knocked down|被ダウン時}', '怒ゲージ最大時にキャラ別コマンド': "{Rage at MAX: the character's command|怒ゲージ最大時にキャラ別コマンド}",
    '本来できないキャンセルが可能になる': "{Cancels what normally can't be|本来できないキャンセルが可能になる}", '怒ゲージ最大時': '{max}',
    '通常技などの発生前に': '{Before a normal move comes out|通常技などの発生前に}', 'レバー入力': '{Any direction|レバー入力}',
    '長く': '{Long|長く}', '短く': '{Short|短く}', '崖つかまり時': '{Hanging from a ledge|崖つかまり時}', 'レバガチャ': '{Wiggle the stick|レバガチャ}',
    'スタートを押しながら剣質を決定': '{Hold Start as you pick the style|スタートを押しながら剣質を決定}', '駆け引きポイント前に': '{Before the mind-game point|駆け引きポイント前に}',
    '｜': '/', 'D継続押し': 'D {hold}', 'を放す': '{release|を放す}', 'ダッシュ中': '{run}',
}
# Notes: a height, a cancel, or text (English where these know it).
HEIGHT = {'構え': 'stance', 'G不能': 'unblockable', '上段': 'high', '中段': 'mid', '下段': 'low', '上': 'high', '中': 'mid', '下': 'low', 'ー': '-',
          '上段投げ': 'throw', '中段投げ': 'throw', '下段投げ': 'throw', '全段投げ': 'throw', 'ダウン投げ': 'throw', '投げ': 'throw'}
NOTE_EN = {
    '自動（正面）': 'Automatic, from the front.', '自動（背面）': 'Automatic, from behind.',
    '男性限定': 'Male opponents only.', '女性限定': 'Female opponents only.', '相手が男性キャラの場合のみ': 'Male opponents only.',
    '投げ抜け不可': "Can't be escaped.", '自動発動': 'Automatic.', '自傷あり': 'Hurts you too.', '体力回復': 'Restores health.',
    '飛び道具相殺': 'Cancels out projectiles.', '派生前と同一ボタンを使用': 'Same button as the move before.',
    'フェイント': 'A feint.', '追い討ち': 'Hits a downed opponent.', '構え': 'A stance.', '移動': 'Movement.',
    '上段当て身': 'Counters high attacks.', '中段当て身': 'Counters mid attacks.', '下段当て身': 'Counters low attacks.',
    '上中段当て身': 'Counters high and mid attacks.', '全段当て身': 'Counters every attack.', '全段当身性能あり': 'Counters every attack.',
    '怒り爆発中は使用不可': "Not during rage explosion.", '玉あり時のみ可能': 'Only with the orb.', '解除': 'Ends it.',
    '入力なしで自動派生': 'Follows on its own.', 'スタミナ半分必要': 'Needs half the stamina.',
    '1試合につき1回のみ使用可能 ※怒ゲージ消失': 'Once a match; empties the rage gauge.',
    '怒ゲージ50%必要': 'Needs 50% rage.', '25%消費': 'Uses 25%.', '相手体力が赤より多いとKOできない': "Can't KO above red health.",
    '2回連続で行うと尻餅をついてしまう': 'Twice in a row and you fall over.', '↖ or ↑を入力しても前方に飛ぶ': 'Jumps forward even with ↖ or ↑.',
}

GC_MOVES = set()     # Japanese names of the moves marked guard cancellable in the list given with --names
# The common actions' names in English
COMMON_EN = {
    '弱攻撃': 'Weak attack', '強攻撃': 'Strong attack', '特殊攻撃': 'Special attack', 'ステップ移動': 'Step', '投げ': 'Throw',
    '移動': 'Move', 'つかみ': 'Grab', '基本投げ': 'Basic throw', '背後投げ': 'Throw from behind',
    '防御崩し（突き放し）': 'Guard break (push away)', '防御崩し（引っ張り）': 'Guard break (pull in)', '投げ抜け': 'Throw escape',
    '軸移動（奥）': 'Sidestep (into the screen)', '軸移動（手前）': 'Sidestep (out of the screen)', 'ステップ（前）': 'Step forward',
    'ステップ（後）': 'Step back', 'ステップ（奥）': 'Step into the screen', 'ステップ（手前）': 'Step out of the screen',
    'ダッシュ': 'Dash', 'ダッシュジャンプ': 'Dash jump', '目ジャンプ': 'Eye jump', '着地キャンセル': 'Landing cancel',
    '防御キャンセル': 'Guard cancel', '弾き返し': 'Deflect', '振り向き': 'Turn around', '追い打ち': 'Pursuit attack',
    '受け身': 'Recovery roll', '移動起き上がり': 'Rolling get-up', '移動起き上がり（前後）': 'Rolling get-up (forward / back)',
    '移動起き上がり（軸変）': 'Rolling get-up (sideways)', '体力回復': 'Recover health', '起き上がり攻撃（中段）': 'Wake-up attack (mid)',
    '起き上がり攻撃（下段）': 'Wake-up attack (low)', 'S・C・S': 'S.C.S.', '秘奥義': 'Secret art', '怒り爆発': 'Rage explosion',
    '一閃': 'Issen (one flash)', 'スーパーキャンセル': 'Super cancel', '基本組み技': 'Basic grapple', '地面転がし投げ': 'Ground roll throw',
    '突き放し': 'Push away', '投げ方向変更': 'Change throw direction', '動作キャンセル（巻き戻し）': 'Move cancel (rewind)',
    '走り込み': 'Run', '大ジャンプ': 'High jump', '小ジャンプ': 'Short jump', 'ジャンプ復帰': 'Jump back up (from a ledge)',
    'クイック復帰': 'Quick recovery (from a ledge)', '初心者モード': 'Beginner mode', '駆け引きポイント': 'Mind-game point',
    'S・C・S 弾き返し': 'S.C.S. deflect',
}

class Node:
    def __init__(self, tag, attrs, parent):
        self.tag, self.attrs, self.parent, self.kids = tag, dict(attrs), parent, []
    def cls(self): return self.attrs.get('class', '').split()
    def has(self, c): return c in self.cls()
    def text(self):
        return ''.join(k if isinstance(k, str) else k.text() for k in self.kids)
    def find_all(self, pred):
        for k in self.kids:
            if isinstance(k, Node):
                if pred(k): yield k
                yield from k.find_all(pred)
    def first(self, c):
        return next(self.find_all(lambda n: n.has(c)), None)
    def children(self, c):
        return [k for k in self.kids if isinstance(k, Node) and k.has(c)]

VOID = {'meta', 'link', 'img', 'br', 'input', 'hr', 'source', 'path', 'use', 'circle', 'rect'}
class Parser(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = Node('root', {}, None); self.cur = self.root
    def handle_starttag(self, tag, attrs):
        n = Node(tag, attrs, self.cur); self.cur.kids.append(n)
        if tag not in VOID: self.cur = n
    def handle_startendtag(self, tag, attrs): self.cur.kids.append(Node(tag, attrs, self.cur))
    def handle_endtag(self, tag):
        n = self.cur
        while n is not None and n.tag != tag: n = n.parent
        if n is not None and n.parent is not None: self.cur = n.parent
    def handle_data(self, d): self.cur.kids.append(d)

def parse(path):
    p = Parser(); p.feed(open(path, encoding='utf-8').read()); return p.root

def fetch(cache, url_path, do_fetch):
    f = os.path.join(cache, url_path.strip('/').replace('/', '_') + '.html')
    if not os.path.exists(f):
        if not do_fetch: return None
        req = urllib.request.Request(SITE + url_path, headers={'User-Agent': 'Mozilla/5.0'})
        open(f, 'wb').write(urllib.request.urlopen(req).read())
        time.sleep(1)
    return f

def cond(t):
    t = t.strip()
    if not t: return ''
    if t in COND: return COND[t]
    if t in '（）・': return {'・': ', '}.get(t, t)
    return '{' + t + '}' if not re.search(r'[（）]', t) else t

def command(node):
    """The input in our notation, and whether it had an 'or 怒時AB' (the EX version)."""
    parts = []
    for g in node.children('command-group'):
        c = g.cls()
        t = g.text().strip()
        if 'is-directions' in c: parts.append(''.join(DIRS.get(ch, ch) for ch in t))
        elif 'is-buttons' in c: parts.append(t.replace('斬', 'S'))
        elif 'is-operator' in c: parts.append({'＋': '+', 'or': ' or ', '・': ', ', '｜': ' / ', '｜': ' / '}.get(t, ' ' + t + ' '))
        else: parts.append(' ' + cond(t) + ' ')
    s = ''.join(parts)
    ex = False
    m = re.search(r'\s*or\s*\{rage\}\s*AB\s*$', s)
    if m: s = s[:m.start()]; ex = True
    s = re.sub(r'\s+', ' ', s).strip()
    s = re.sub(r'\s*,\s*', ', ', s)
    return ('&ex; ' + s if ex else s), ex

def notes(node):
    """height, cancel, extra input marks, note text"""
    if node is None: return '', '', '', ''
    spans = node.children('move-note')
    texts = [s.text() for s in spans] if spans else [node.text()]
    items = [x.strip() for t in texts for x in re.split(r'\s*[/／]\s*', t) if x.strip()]
    height, cancel, marks, out = '', '', [], []
    for it in items:
        if re.fullmatch(r'[○×](・[○×])*', it):       # per hit: cancellable if any hit is
            cancel = 'yes' if '○' in it else 'no'; continue
        if it in ('キャンセル発動可', 'キャンセル発動可能'): cancel = 'yes'; continue
        if it == 'キャンセル発動不可': cancel = 'no'; continue
        if it in ('G不能', 'ガード不能', '上段G不能', '上段ガード不能技'): marks.append('&ub;'); continue
        if it in HEIGHT and not height: height = HEIGHT[it]; continue
        if re.fullmatch(r'(上|中|下|ー|構え|G不能)(・(上|中|下|ー|構え|G不能))+', it) and not height:
            height = ','.join(HEIGHT[x] for x in it.split('・')); continue
        if re.fullmatch(r'(上段|中段|下段)( or (上段|中段|下段))+', it) and not height:
            height = '/'.join(HEIGHT[x] for x in it.split(' or ')); continue
        m = re.fullmatch(r'投げ抜け:([A-D]+)(.*)', it)
        if m: out.append('Throw escape: ' + m.group(1) + (' ' + m.group(2) if m.group(2) else '') + '.'); continue
        out.append(NOTE_EN.get(it, it))
    return height, cancel, ' '.join(marks), ' '.join(out)

WORDS = {'1': 'Down-back', '2': 'Down', '3': 'Down-forward', '4': 'Back', '6': 'Forward', '7': 'Up-back', '8': 'Up', '9': 'Up-forward'}
def auto_name(inp):
    """An English name for a move the site leaves unnamed (the normals): "Crouching A", "Forward A"."""
    s = inp
    s = s.replace('{crouch}', 'Crouching').replace('{turned}', 'Back-turned').replace('&close;', 'Close').replace('{far}', 'Far')
    s = s.replace('&air;', 'Jumping').replace('{run}', 'Running').replace('&ex;', '')
    s = re.sub(r'\{([^|}]*)\|[^}]*\}', r'\1', s)
    s = re.sub(r'\{([^}]*)\}', r'\1', s)
    s = re.sub(r'(?<![A-Za-z0-9])([1-46-9])\+?(?=[A-DS])', lambda m: WORDS[m.group(1)] + ' ', s)
    s = re.sub(r'[1-9]+\+?', lambda m: ''.join('↙↓↘←N→↖↑↗'[int(c) - 1] for c in m.group(0).rstrip('+')) + ' ', s)
    return re.sub(r'\s+', ' ', s).strip()

def norm(s):
    s = unicodedata.normalize('NFKC', s)
    s = re.sub(r'^[\s─-╿>]*', '', s)
    return re.sub(r'\s+', '', s)

def moves(branch, depth, out, kind_line, names):
    mv = branch.children('move')
    if mv:
        m = mv[0]
        name_n = m.first('move-name')
        ja = re.sub(r'\s+', ' ', name_n.text()).strip() if name_n else ''
        cmd = m.first('command')
        inp, _ = command(cmd) if cmd is not None else ('', False)
        height, cancel, marks, note = notes(m.first('move-notes'))
        if marks: inp = (marks + ' ' + inp).strip()
        if not ja:
            ja = (cmd.attrs.get('aria-label') or '') if cmd is not None else ''
            en = auto_name(inp)
        else:
            en = names.get(norm(ja), '')
        if norm(ja) in GC_MOVES and '&gc;' not in inp:      # guard cancellable, as the list filled in by hand says
            inp = '&gc; ' + inp
        common_en = {norm(k): v for k, v in COMMON_EN.items()}
        if not en and norm(ja) in common_en: en = common_en[norm(ja)]
        fields = [('>' * depth + ' ' if depth else '') + en, ja, inp, note, height, cancel]
        while len(fields) > 3 and not fields[-1]: fields.pop()
        out.append('move = ' + ' | '.join(f.replace('|', '/') if i != 2 else f for i, f in enumerate(fields)))
    for ch in branch.children('move-children'):
        for b in ch.children('move-branch'): moves(b, depth + 1, out, kind_line, names)

def page_moves(root, names, common=False):
    out = []
    for g in root.find_all(lambda n: n.tag == 'details' and n.has('group')):
        head = g.first('group-heading')
        ja = head.text().strip() if head else ''
        if common and ja not in ('ボタン説明', '共通動作', 'S・C・S（共通）'): continue
        if ja in KIND: out.append('kind = ' + KIND[ja])
        else: out.append('group = ' + GROUP_EN.get(ja, ja) + ' | ' + ja)
        content = g.first('group-content')
        if content is None: continue
        for b in content.children('move-branch'): moves(b, 0, out, None, names)
    return out

def read_names(path):
    """English names by Japanese name, and the characters' own lines, from a list already filled in."""
    names, chars, cur = {}, {}, None
    if not path or not os.path.exists(path): return names, chars
    for line in open(path, encoding='utf-8-sig'):
        t = line.strip()
        m = re.match(r'\[character ([0-9A-Fa-f]+)\]', t)
        if m: cur = int(m.group(1), 16); chars[cur] = {'head': [], 'en': '', 'ja': ''}; continue
        if cur is None: continue
        m = re.match(r'(en|ja)\s*=\s*(.*)$', t)
        if m: chars[cur][m.group(1)] = m.group(2).strip(); continue
        if t.startswith(';'): chars[cur]['head'].append(t); continue
        m = re.match(r'(move|followup|normal|command|special|super)\s*=\s*(.*)$', t)
        if m:
            f = [x.strip() for x in m.group(2).split('|')]
            if len(f) >= 3 and f[1] and re.search(r'(^|\s)(GC|&gc;)(\s|$)', ' '.join(f[2:])):
                GC_MOVES.add(norm(f[1]))
            if len(f) >= 2 and f[0] and f[1]:
                en = re.sub(r'^[\s─-╿>]*', '', f[0])
                if en.startswith('POW '): en = en[4:]
                names.setdefault(norm(f[1]), en)
    return names, chars

def main():
    cache = sys.argv[1]
    do_fetch = '--fetch' in sys.argv
    old = sys.argv[sys.argv.index('--names') + 1] if '--names' in sys.argv else None
    game_arg = sys.argv[sys.argv.index('--game') + 1] if '--game' in sys.argv else None
    os.makedirs(cache, exist_ok=True)
    for folder, (game, title) in GAMES.items():
        if game_arg and game != game_arg: continue
        names, chars = read_names(old if game == 'sams64_2' else None)
        out = []
        idx = fetch(cache, '/' + folder + '/', do_fetch)
        out.append('[common]')
        out += page_moves(parse(idx), names, common=True)
        out.append('')
        for n, (slug, en, wid) in enumerate(SLUGS):
            for si, (style, style_en, style_ja) in enumerate(STYLES):
                f = fetch(cache, '/%s/%s/%s/' % (folder, slug, style), do_fetch)
                if not f: continue
                root = parse(f)
                title_n = next(root.find_all(lambda x: x.tag == 'title'), None)
                ja = title_n.text().split(' ')[0] if title_n else ''
                if game == 'sams64_2':
                    if wid is None: continue
                    cid = WR_BUST.get(slug, wid + 0x10) if si else wid
                else:
                    cid = n * 2 + si        # SS64's ids aren't known yet (no char_id_ram): placeholders
                c = chars.get(cid, {})
                out.append('[character %02X]' % cid)
                out += c.get('head', [])
                out.append('en = ' + (c.get('en') or '%s (%s)' % (en, style_en)))
                out.append('ja = ' + (ja or c.get('ja', '')))
                out += page_moves(root, names)
                out.append('')
        # characters the site doesn't list (bosses, support characters): their lines as they were
        if game == 'sams64_2':
            done = set(int(l[11:13], 16) for l in out if l.startswith('[character '))
            for cid in sorted(chars):
                if cid in done: continue
                c = chars[cid]
                out.append('[character %02X]' % cid)
                out += c['head']
                out.append('en = ' + c['en'])
                out.append('ja = ' + c['ja'])
                out.append('')
        head = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'movelist_header.txt'), encoding='utf-8').read()
        file = 'movelist.ini' if game == 'sams64' else 'movelist_%s.ini' % game
        ids = (' as RAM 0x802FC863 / 0x802FC867 have it' if game == 'sams64_2' else
               ': not known yet in this game (no char_id_ram),\n;                  so these are placeholders, two per character (Slash, Bust)')
        head = head.replace('{TITLE}', title).replace('{FILE}', file).replace('{IDS}', ids).replace('\r\n', '\n')
        out_dir = sys.argv[sys.argv.index('--out') + 1] if '--out' in sys.argv else cache
        path = os.path.join(out_dir, 'movelist_%s.ini' % game)
        open(path, 'w', encoding='utf-8', newline='\r\n').write(head + '\n' + '\n'.join(out) + '\n')
        print('wrote', path, sum(1 for l in out if l.startswith('move')), 'moves')

if __name__ == '__main__':
    main()
