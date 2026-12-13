#include "fyre/showcase/showcase_controller.h"

namespace fyre::showcase {

std::string tokensVssBody() {
    return R"VSS(/* Shared dialect-agnostic design tokens (`text/vss`) */
@layer tokens {
  :root {
    --surface: #0f172a;
    --card-bg: #161f30;
    --card-border: #283548;
    --accent: #38bdf8;
    --accent-warm: #f97316;
    --success: #22c55e;
    --danger: #ef4444;
    --text-primary: #f8fafc;
    --text-muted: #94a3b8;
    --radius-card: 12;
    --pad-card: 14;
  }
}

@media (prefers-color-scheme: light) {
  @layer tokens {
    :root {
      --surface: #f8fafc;
      --card-bg: #ffffff;
      --card-border: #cbd5e1;
      --accent: #0284c7;
      --text-primary: #0f172a;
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

    & Text.muted {
      .text_color(var(--text-muted, #94a3b8));
    }
  }

  Card.vss-showcase-card {
    .bg_color(#132038);
    .border_width(2);
    .border_color(var(--accent, #38bdf8));
    .radius(14);
    .pad_all(16);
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
        <Text style=".text_font(14).text_color(#e2e8f0)">Body copy at 14px with crisp UTF-8 wrapping across embedded, kiosk, and automotive displays.</Text>
        <Label style=".text_font(12).text_color(#38bdf8).text_letter_space(2)">TRACKED CAPTION | 12PX TELEMETRY READOUT</Label>
        <Label style=".text_font(10).text_color(#94a3b8)">Compact 10px status label for 360x360 round wearables and 480x320 TFT panels.</Label>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/buttons") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Buttons, Menus &amp; Actions</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Buttons, Menus &amp; Actions</Heading>
        <Text class="muted">Native lv_button variants, semantic roles, disabled state, dropdown menus, and PascalCase Link elements.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="10">
          <Button id="btn-primary">Primary Action</Button>
          <Button id="btn-tonal" variant="tonal">Tonal Action</Button>
          <Button id="btn-outlined" variant="outlined">Outlined</Button>
          <Button id="btn-plain" variant="plain">Plain</Button>
          <Button id="btn-danger" role="destructive">Emergency Stop</Button>
          <Button id="btn-disabled" disabled="true">Locked</Button>
        </HStack>
        <Divider/>
        <HStack spacing="12">
          <Dropdown id="mode-menu" options="Normal,Eco,Sport,Track,Diagnostic" selected="0"/>
          <Link href="/navigation">Jump to Navigation Stack</Link>
          <Badge class="accent-pill">LVGL 9.6</Badge>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/forms") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Forms &amp; Controls</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Forms &amp; Controls</Heading>
        <Text class="muted">Bidirectional LVGL 9 input controls synchronizing ControlState via EditControl.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="14">
          <TextField id="device-name" value="kiosk-lobby-01" placeholder="Device Hostname"/>
          <TextField id="pin-code" value="4821" password="true" placeholder="PIN"/>
        </HStack>
        <TextArea id="notes" value="Factory calibration verified." placeholder="Operator notes"/>
        <HStack spacing="16">
          <Switch id="hvac-switch" isOn="true"/>
          <Checkbox id="telemetry-cb" checked="true" label="Stream CAN Telemetry"/>
          <Spinbox id="temp-spin" value="22" min="16" max="30" digits="2"/>
        </HStack>
        <HStack spacing="16">
          <Slider id="brightness-slider" value="72" in="0...100"/>
          <Arc id="fan-arc" value="65" min="0" max="100" style=".arc_color(#38bdf8).arc_width(10)"/>
          <Roller id="zone-roller" options="Zone A,Zone B,Zone C,Lobby" selected="1"/>
        </HStack>
        <Calendar id="maint-cal" year="2026" month="12" day="13"/>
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
        <ProgressView id="soc-bar" value="84" min="0" max="100" style=".indicator_color(#22c55e)"/>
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
        <Text class="muted">LVGL Flex &amp; Grid containers: VStack, HStack, ZStack, Grid, Card, GroupBox, Section, Spacer, Divider.</Text>
      </Card>
      <Grid spacing="10">
        <Card style=".width(210).bg_color(#1e293b).pad_all(12).radius(10)">
          <Heading level="3">Tile 1</Heading>
          <Text class="muted">Flex wrap grid tile</Text>
        </Card>
        <Card style=".width(210).bg_color(#1e293b).pad_all(12).radius(10)">
          <Heading level="3">Tile 2</Heading>
          <Text class="muted">Zero-CSS manual layout</Text>
        </Card>
        <Card style=".width(210).bg_color(#1e293b).pad_all(12).radius(10)">
          <Heading level="3">Tile 3</Heading>
          <Text class="muted">Measured via lv_obj_get_coords</Text>
        </Card>
      </Grid>
      <GroupBox title="GroupBox Container">
        <HStack spacing="10" style=".width(100%)">
          <Badge color="#0ea5e9">Leading</Badge>
          <Spacer/>
          <Badge color="#6366f1">Trailing</Badge>
        </HStack>
        <Divider/>
        <Section>
          <ZStack style=".width(160).height(44)">
            <RoundedRectangle width="160" height="44" cornerRadius="10" fill="#1d4ed8"/>
            <Label style=".align(.center).text_color(#ffffff)">ZStack Overlay</Label>
          </ZStack>
        </Section>
      </GroupBox>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/collections") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Lists, Tables &amp; Collections</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Lists, Tables &amp; Collections</Heading>
        <Text class="muted">Native lv_table telemetry grid, interactive ListItem rows, and TabView segments.</Text>
      </Card>
      <Card class="hero-card">
        <Table id="sensor-table" headers="Node,Bus,Temp,Status" data="MCU-01,SPI0,42C,OK;HMI-02,I2C1,38C,OK;BMS-03,CAN0,35C,OK"/>
      </Card>
      <TabView id="collection-tabs">
        <Tab title="Sensors">
          <List>
            <ListItem id="item-1"><Label>IMU-6050 Accelerometer | 100 Hz</Label></ListItem>
            <ListItem id="item-2"><Label>BME-280 Environmental | 2 Hz</Label></ListItem>
          </List>
        </Tab>
        <Tab title="Actuators">
          <List>
            <ListItem id="item-3"><Label>PWM Fan Controller | 65%</Label></ListItem>
            <ListItem id="item-4"><Label>Haptic Linear Resonant Driver</Label></ListItem>
          </List>
        </Tab>
      </TabView>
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
        <Text class="muted">Native LVGL Chart series, Scale ticks, Line vectors, Canvas, and geometric shape primitives.</Text>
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
        <Canvas width="200" height="54"/>
      </Card>
    </VStack>
  </body>
</vml>)VML";
    }

    if (routePath == "/animations") {
        return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Motion &amp; Animations</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="hero-card">
        <Heading level="2">Motion &amp; Reduced-Motion Sync</Heading>
        <Text class="muted">LVGL style transition durations (`anim_time`) and spinners automatically respect system `reduced-motion`.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="16">
          <Spinner style=".anim_time(900)"/>
          <Arc value="74" min="0" max="100" interactive="false" style=".arc_color(#a855f7).anim_time(250)"/>
          <RoundedRectangle width="120" height="44" cornerRadius="12" fill="#0ea5e9" style=".anim_time(200)"/>
        </HStack>
        <HStack spacing="12">
          <Button id="toggle-reduced-motion">Toggle Reduced Motion</Button>
          <Badge color="#a855f7">60 FPS Software Draw</Badge>
        </HStack>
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
        <Text class="muted">Bounded LRU FyreImageLoader supporting PNG/BMP/data-URI/procedural buffers with pixel downsampling caps.</Text>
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
        <Text class="muted">16-entry LRU frozen snapshots, goHistory clamped +-1024, distinct sheet vs fullScreenCover, and lv_msgbox dialogs.</Text>
      </Card>
      <Card class="hero-card">
        <HStack spacing="10">
          <NavigationLink href="/navigation/detail-1">Push Detail #1</NavigationLink>
          <NavigationLink href="/navigation/detail-2">Push Detail #2</NavigationLink>
          <Button id="nav-alert">Trigger Alert</Button>
          <Button id="nav-confirm" variant="tonal">Trigger Confirm</Button>
        </HStack>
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
      <HStack spacing="8"><Button action="retry">Retry</Button><Button action="back">Dismiss</Button></HStack>
    </VStack>
    <VStack template="error" presentation="replace" style=".pad_all(14)">
      <Heading level="3">Route Unavailable</Heading>
      <Text context="statusCode">503</Text>
      <Text context="failedURL">https://fyre.local/offline-503</Text>
      <HStack spacing="8"><Button action="retry">Retry</Button><Button action="reload">Reload</Button><Button action="back">Back</Button></HStack>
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
        <Link href="javascript:alert(1)">Sanitized Unsafe Link (FYRE-ATTR-001)</Link>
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
