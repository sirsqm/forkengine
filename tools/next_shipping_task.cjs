// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
const fs = require('fs');
const path = require('path');
const root = path.resolve(__dirname, '..');
const queue = fs.readFileSync(path.join(root, 'docs/SHIPPING_QUEUE.md'), 'utf8');
const completed = new Set(fs.readFileSync(path.join(root, 'docs/shipping-completed.txt'), 'utf8')
    .split(/\r?\n/).map(line => line.trim()).filter(line => line && !line.startsWith('#')));
const slugs = [...queue.matchAll(/^### `([a-z0-9-]+)`/gm)].map(match => match[1]);
if (!slugs.length || new Set(slugs).size !== slugs.length) throw Error('Invalid shipping queue');
const next = slugs.find(slug => !completed.has(slug));
if (next) console.log(next);
