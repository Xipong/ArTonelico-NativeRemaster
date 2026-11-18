# In-game System → PC settings at 1440p

Windows x64 `3b569ca`, native DX12 on an RX 6800 XT, 100% render target. Two runs used the installed component data, the same isolated memory card and controller timeline, and a 2560×1440 window. Capture read the submitted native drawable after the final blit, not the 2560×1792 GS source. No desktop debug menu was opened.

At source frame 11600 both runs showed the retail System page. At 11760 both had entered PC settings with Resolution selected. At 11824 the highlight and both arrows moved to Fullscreen; at 12060 the preview row was selected after changing the cap. Both runs completed 12141 frames, with 12134 successful presents, zero failures, and unchanged QA cards.

| Frame 11760 | 4:3 | 16:9 |
|---|---|---|
| Active viewport (x,y,w,h) | 320,0,1920,1440 | 0,0,2560,1440 |
| Connected purple highlight bounds, physical pixels (half-open) | [1040,1970) × [250,337) | [908,2276) × [250,337) |

For the highlight measurement, use RGB channels as signed integers, take pixels with R>90, B>145, B−G>70 and R−G>36 in rows [220,420), then take the main connected component. It measures the colored selection, not the entire bezel or arrow span. Classic keeps the staggered retail layout; wide rows share left/right edges and the selection gains width without increasing height. Both arrows, the title, resolution value, last row and contextual hint are visible. The inherited background artwork and Japanese button legend are distinct from the new PC controls; this comparison is not proof they have been remastered.

A focus-loss rollback in frame 12140 also exposed an English message truncated by the guest widget. Compact the known host success messages before the 30-glyph boundary, then localize; unknown errors must remain errors. The screenshots above are from before that text-only fix.
