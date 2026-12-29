// Development only. Both hardware and the viewer consume the resulting fonts.
import { createHash } from 'node:crypto'
import { execFileSync } from 'node:child_process'
import { readFileSync, readdirSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const project = fileURLToPath(new URL('../apps/remote/', import.meta.url))
const main = join(project, 'main')
const source = resolve(process.argv[2] ?? '.local/remote-dev/font/NotoSansTC-Medium.otf')
const tool = resolve(process.argv[3] ?? '.local/remote-dev/font/node_modules/lv_font_conv/lv_font_conv.js')
const hash = createHash('sha256').update(readFileSync(source)).digest('hex')
if (hash !== 'bf206dca0975779bac71cb49a037a364156ca98a0c431b1b7d6b29fb8952ac7e')
  throw new Error('Expected Noto Sans TC Medium 2.004')
if (JSON.parse(readFileSync(join(dirname(tool), 'package.json'))).version !== '1.5.3')
  throw new Error('Use lv_font_conv 1.5.3')

const strings = readdirSync(main).filter(name => name.endsWith('.c'))
  .map(name => readFileSync(join(main, name), 'utf8')).join('')
const symbols = [...new Set(strings.match(/[^\x00-\x7f]/gu))].sort().join('')
for (const [name, size] of [['small', 24], ['label', 29], ['digits', 124]]) {
  const chars = name === 'digits' ? ['--symbols', '0123456789:-h'] : ['--range', '32-126', '--symbols', symbols]
  execFileSync(process.execPath, [tool, '--format', 'bin', '--bpp', '4', '--no-compress',
    '--no-kerning', '--size', String(size), '--font', source, ...chars, '-o',
    join(project, 'fonts', name + '.lvfont')], {stdio: 'inherit'})
}
