#include "fyre/showcase/showcase_controller.h"

namespace fyre::showcase {

std::string tokensVssBody() {
    return R"VSS(/* Shared dialect-agnostic design tokens (`text/vss`) */
@layer tokens {
  :root {
    --surface: #0f172a;
    --card-bg: #161f30;
    --vss-card-bg: #132038;
    --tile-bg: #1e293b;
    --card-border: #283548;
    --accent: #38bdf8;
    --accent-warm: #f97316;
    --success: #22c55e;
    --danger: #ef4444;
    --text-primary: #f8fafc;
    --text-body: #e2e8f0;
    --text-muted: #94a3b8;
    --radius-card: 12;
    --pad-card: 14;
  }
}

@media (prefers-color-scheme: light) {
  @layer tokens {
    :root {
      --surface: #f1f5f9;
      --card-bg: #ffffff;
      --vss-card-bg: #eff6ff;
      --tile-bg: #f8fafc;
      --card-border: #cbd5e1;
      --accent: #0284c7;
      --text-primary: #0f172a;
      --text-body: #1e293b;
      --text-muted: #475569;
    }
  }
}
)VSS";
}

std::string lvglVssBody() {
    return R"VSS(/* Native LVGL 9 View Style Sheet (`text/lvgl+vss`) */
@import url("/styles/tokens.vss") layer(tokens);

@layer base {
  VStack.page {
    .pad_all(16);
    .pad_row(12);
    .width(100%);
  }

  Card.hero-card {
    .bg_color(var(--card-bg, #161f30));
    .border_color(var(--card-border, #283548));
    .border_width(1);
    .radius(var(--radius-card, 12));
    .pad_all(var(--pad-card, 14));

    & Heading {
      .text_color(var(--text-primary, #f8fafc));
    }

    & Title {
      .text_color(var(--text-primary, #f8fafc));
    }

    & Label {
      .text_color(var(--text-body, #e2e8f0));
    }

    & Text {
      .text_color(var(--text-body, #e2e8f0));
    }

    & Text.muted {
      .text_color(var(--text-muted, #94a3b8));
    }

    & Label.muted {
      .text_color(var(--text-muted, #94a3b8));
    }
  }

  Card.tile-card {
    .bg_color(var(--tile-bg, #1e293b));
    .border_color(var(--card-border, #283548));
    .border_width(1);
    .radius(10);
    .pad_all(12);

    & Heading {
      .text_color(var(--text-primary, #f8fafc));
    }

    & Text.muted {
      .text_color(var(--text-muted, #94a3b8));
    }
  }

  Card.vss-showcase-card {
    .bg_color(var(--vss-card-bg, #132038));
    .border_width(2);
    .border_color(var(--accent, #38bdf8));
    .radius(14);
    .pad_all(16);

    & Heading {
      .text_color(var(--text-primary, #f8fafc));
    }

    & Text.muted {
      .text_color(var(--text-muted, #94a3b8));
    }
  }

  Badge.accent-pill {
    .bg_color(var(--accent, #38bdf8));
    .radius(.circle);
    .pad_hor(10);
    .pad_ver(4);
  }

  Badge.reset-demo {
    .bg_color(#ef4444);
    reset;
    .bg_color(#10b981);
    .radius(.circle);
  }
}

@supports (bg_color(#38bdf8)) {
  Card.supports-verified {
    .border_color(#22c55e);
    .border_width(2);
  }
}

@supports (nonExistentLvglShader(99)) {
  Card.supports-verified {
    .border_color(#ef4444);
  }
}
)VSS";
}

std::string staticRouteVml(std::string_view routePath) {
    if (routePath == "/typography") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Typography &amp; Fonts</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Title>Typography &amp; Font Scale</Title>
        <Text class="muted">LVGL 9 built-in Montserrat scale + TinyTTF SFNT @font-face registry (16 MiB cap, WOFF/WOFF2 guarded).</Text>
      </Card>
      <Card class="hero-card">
        <Heading level="1">Heading Level 1 (28px)</Heading>
        <Heading level="2">Heading Level 2 (22px)</Heading>
        <Heading level="3">Heading Level 3 (18px)</Heading>
        <Heading level="4">Heading Level 4 (16px)</Heading>
        <Divider/>
        <Text style=".text_font(16)">Body copy at 16px with crisp UTF-8 wrapping across embedded, kiosk, automotive, and HiDPI desktop displays.</Text>
        <Label style=".text_font(14).text_color(#0284c7).text_letter_space(2)">TRACKED CAPTION | 14PX TELEMETRY READOUT</Label>
        <Label class="muted" style=".text_font(12)">Compact 12px status label for 360x360 round wearables and 480x320 TFT panels.</Label>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/indicators") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Indicators &amp; Feedback</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Indicators &amp; Feedback</Heading>
        <Text class="muted">Progress bars, indeterminate spinners, arc gauges, hardware LEDs, badges, and ARIA live status regions.</Text>
      </Card>
      <Card class="hero-card">
        <Label>Firmware Flash Progress (68%)</Label>
        <Bar id="flash-bar" value="68" min="0" max="100" style=".indicator_color(#38bdf8)"/>
        <Label>Battery State of Charge (84%)</Label>
        <ProgressView id="soc-bar" value="0.84" min="0" max="1" style=".indicator_color(#22c55e)"/>
        <HStack spacing="18">
          <Spinner id="busy-spinner"/>
          <Arc id="rpm-gauge" value="78" min="0" max="100" interactive="false" style=".arc_color(#f97316).arc_width(12)"/>
          <VStack spacing="8">
            <HStack spacing="8"><Led color="#22c55e" on="true"/><Label>CAN Bus Online</Label></HStack>
            <HStack spacing="8"><Led color="#f59e0b" on="true"/><Label>Sensor Warmup</Label></HStack>
            <HStack spacing="8"><Led color="#ef4444" on="false"/><Label>Fault Cleared</Label></HStack>
          </VStack>
        </HStack>
        <HStack spacing="10">
          <Badge role="status" aria-live="polite" color="#22c55e">NOMINAL</Badge>
          <Badge role="alert" aria-live="assertive" color="#f59e0b">OTA READY</Badge>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/layout") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Layout &amp; Grids</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Layout &amp; Grids</Heading>
        <Text class="muted">Native LVGL Flex &amp; Grid containers: VStack, HStack, ZStack, Grid (columns="3"), Card, GroupBox, Section, Spacer, Divider.</Text>
      </Card>
      <Grid columns="3" spacing="10">
        <Card class="tile-card">
          <Heading level="3">Tile 1</Heading>
          <Text class="muted">Native LV_LAYOUT_GRID cell (0,0)</Text>
        </Card>
        <Card class="tile-card">
          <Heading level="3">Tile 2</Heading>
          <Text class="muted">Equal fractional fr(1) columns</Text>
        </Card>
        <Card class="tile-card">
          <Heading level="3">Tile 3</Heading>
          <Text class="muted">Measured via lv_obj_get_coords</Text>
        </Card>
      </Grid>
      <GroupBox title="GroupBox Container">
        <HStack spacing="10" wrap="false" style=".width(100%)">
          <Badge color="#0ea5e9">Leading</Badge>
          <Spacer/>
          <Badge color="#6366f1">Trailing</Badge>
        </HStack>
        <Divider/>
        <Section>
          <ZStack style=".width(180).height(44)">
            <RoundedRectangle width="180" height="44" cornerRadius="10" fill="#1d4ed8"/>
            <Label style=".align(.center).text_color(#ffffff)">ZStack Overlay</Label>
          </ZStack>
        </Section>
      </GroupBox>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/graphics") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Graphics, Shapes &amp; Charts</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Graphics, Shapes &amp; Charts</Heading>
        <Text class="muted">Native LVGL Chart series, Scale ticks, Line vectors, live lv_canvas waveform drawing, and geometric primitives.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="12">
          <Rectangle width="60" height="40" fill="#38bdf8"/>
          <RoundedRectangle width="72" height="40" cornerRadius="12" fill="#6366f1"/>
          <Circle diameter="42" fill="#22c55e"/>
          <Capsule width="88" height="36" fill="#f97316"/>
          <Line points="0,32;24,10;48,26;76,4;104,20" color="#38bdf8" width="3"/>
        </HStack>
        <HStack spacing="16">
          <Chart id="power-chart" type="line" min="0" max="100" color="#38bdf8" points="22,35,48,60,54,78,86,74,90"/>
          <Chart id="load-chart" type="bar" min="0" max="100" color="#22c55e" points="40,65,55,80,72,91"/>
        </HStack>
        <Scale id="speed-scale" mode="horizontal" min="0" max="120" ticks="25" majorEvery="5"/>
        <Canvas width="280" height="84"/>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/media") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Images &amp; Async Media</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Images &amp; AsyncImage Phase Slots</Heading>
        <Text class="muted">Bounded LRU FyreImageLoader supporting PNG/BMP/data-URI/procedural buffers with off-thread async network decoding.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="12">
          <VStack spacing="4">
            <Image src="fyre://aurora" alt="Aurora"/>
            <Label>fyre://aurora</Label>
          </VStack>
          <VStack spacing="4">
            <Image src="fyre://sunset" alt="Sunset"/>
            <Label>fyre://sunset</Label>
          </VStack>
          <VStack spacing="4">
            <Image src="fyre://emerald" alt="Emerald"/>
            <Label>fyre://emerald</Label>
          </VStack>
        </HStack>
        <Divider/>
        <AsyncImage src="fyre://broken" alt="Fallback Alt">
          <VStack template="phase.failure" spacing="4">
            <Badge color="#ef4444">phase.failure slot rendered cleanly</Badge>
            <Label>Broken image URL recovered without crashing</Label>
          </VStack>
        </AsyncImage>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/navigation") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Navigation, Sheets &amp; Dialogs</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Navigation Stack, Modals &amp; FIFO Dialogs</Heading>
        <Text class="muted">16-entry LRU frozen snapshots, goHistory clamped +-1024, distinct Sheet vs FullScreenCover on lv_layer_top, and backdrop-modal lv_msgbox dialogs.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="10">
          <NavigationLink href="/navigation/detail-1">Push Detail #1</NavigationLink>
          <NavigationLink href="/navigation/detail-2">Push Detail #2</NavigationLink>
          <Button id="nav-alert">Trigger Alert</Button>
          <Button id="nav-confirm" variant="tonal">Trigger Confirm</Button>
          <Button id="nav-prompt" variant="outlined">Trigger Prompt</Button>
          <Button id="nav-sheet" variant="outlined">Open Sheet</Button>
          <Button id="nav-cover" variant="outlined">Open FullScreenCover</Button>
        </HStack>
        <Label id="nav-status" class="muted">Last dialog/modal: none</Label>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/navigation/detail-1") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Navigation Detail #1</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Navigation Detail #1</Heading>
        <Text class="muted">Pushed onto NavigationCoordinator stack; previous screen captured in 16-entry frozen snapshot LRU.</Text>
        <HStack spacing="10">
          <NavigationLink href="/navigation/detail-2">Push Detail #2</NavigationLink>
          <Button action="back">Go Back</Button>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/navigation/detail-2") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Navigation Detail #2</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Navigation Detail #2</Heading>
        <Text class="muted">Deep stack leaf screen ready for goBack() or popToRoot().</Text>
        <HStack spacing="10">
          <Button action="back">Go Back</Button>
          <NavigationLink href="/navigation">Pop to Root</NavigationLink>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/lifecycle") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Lifecycle Templates &amp; Offline</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
    <VStack template="disconnected" presentation="overlay" style=".pad_all(14)">
      <Heading level="3">Offline Mode</Heading>
      <Text context="errorMessage">Network unreachable.</Text>
      <HStack spacing="8"><Button action="retry">Retry</Button><Button action="back" variant="outlined">Dismiss</Button></HStack>
    </VStack>
    <VStack template="error" presentation="replace" style=".pad_all(14)">
      <Heading level="3">Route Unavailable</Heading>
      <Text context="statusCode">503</Text>
      <Text context="failedURL">https://fyre.local/offline-503</Text>
      <HStack spacing="8"><Button action="retry">Retry</Button><Button action="reload" variant="tonal">Reload</Button><Button action="back" variant="outlined">Back</Button></HStack>
    </VStack>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">4-Tier Lifecycle Cascade &amp; Offline PWA</Heading>
        <Text class="muted">Live &lt;head&gt; -&gt; Per-Origin SHA-256 JSON Disk Cache (128 KiB / 32 LRU) -&gt; Bundled -&gt; Built-in.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="10">
          <Button id="sim-offline">Simulate Disconnected</Button>
          <Button id="sim-503" variant="tonal">Trigger HTTP 503</Button>
          <Button action="retry" variant="outlined">Zero-JS Retry</Button>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/resiliency") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Resiliency &amp; Diagnostics Lab</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Resiliency &amp; Diagnostics Lab</Heading>
        <Text class="muted">Intentional fault injection proving zero-crash isolation across all FYRE-* diagnostic families.</Text>
      </Card>
      <Card class="hero-card">
        <UnknownEmbeddedWidget>
          <Label>Transparent fallback child inside FYRE-TAG-001 unknown tag</Label>
        </UnknownEmbeddedWidget>
        <vstack>
          <Label>Casing typo FYRE-TAG-002 suggestion: Did you mean &lt;VStack&gt;?</Label>
        </vstack>
        <VStack style=".overlay(content: :missingSlot)">
          <Label>Missing slot FYRE-TAG-003 recovered</Label>
        </VStack>
        <VStack style=".unknownModifier(123).bg_color(notAColor).arc_color(#38bdf8)">
          <Label>FYRE-MOD-001, FYRE-MOD-002, FYRE-MOD-003 isolated</Label>
        </VStack>
        <Slider value="NaN" min="100" max="10"/>
        <Link id="unsafe-link" href="javascript:alert(1)">Sanitized Unsafe Link (FYRE-ATTR-001)</Link>
        <ExplodingWidget/>
        <Label role="status" aria-label="Accessible Status" aria-hint="Verified" aria-valuenow="50" aria-valuemin="0" aria-valuemax="100" aria-valuetext="50 percent" aria-live="polite">WAI-ARIA 13-attribute node intact after faults</Label>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    return R"VML(<!doctype lvgl+vml>
<vml>
  <head><title>Fyre LVGL</title></head>
  <body><VStack class="page"><ContentUnavailableView title="Route Not Found" description="Use the sidebar to pick a showcase screen."/></VStack></body>
</vml>)VML";
}

} // namespace fyre::showcase
