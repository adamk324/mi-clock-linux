// SPDX-License-Identifier: GPL-2.0
/*
 * Shows pictures of the graphics system (DRM/KMS) on the Mi Smart Clock.
 *
 * The bootloader has started the panel, and it runs all the time. This driver
 * leaves it like that: it only tells the display chip (the overlay engine, OVL)
 * where the picture for its lowest layer is. When nobody shows anything, the
 * layer goes back to the picture of /dev/fb0. So it can be loaded and removed
 * at any time, but it cannot turn the panel on, or change its size or rate.
 */
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_mode_config.h>
#include <drm/drm_modes.h>
#include <drm/drm_print.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define OVL_INTEN	0x0004
#define OVL_INTSTA	0x0008
#define  OVL_FRAME_DONE	BIT(1)
#define OVL_L0_CON	0x0030
#define  OVL_USE_ALPHA	BIT(8)
#define OVL_L0_ADDR	0x0f40

#define WIDTH	480
#define HEIGHT	800

struct clockdrm {
	struct drm_device drm;
	struct drm_simple_display_pipe pipe;
	struct drm_connector connector;
	void __iomem *ovl;
	u32 old_addr, old_con, old_inten;
	atomic_t users;		/* programs that have the device open */
	/* The next picture, and who wants to know when it is there. Under event_lock. */
	bool waiting;
	u32 next;
	struct drm_pending_vblank_event *event;
};

static const struct drm_display_mode clockdrm_mode = {
	DRM_MODE_INIT(60, WIDTH, HEIGHT, 52, 86),
};

static struct clockdrm *to_clockdrm(struct drm_device *drm)
{
	return container_of(drm, struct clockdrm, drm);
}

/* The chip has read the last line: a new address now changes whole pictures only. */
static irqreturn_t clockdrm_irq(int irq, void *data)
{
	struct clockdrm *c = data;
	struct drm_crtc *crtc = &c->pipe.crtc;
	unsigned long flags;

	if (!(readl(c->ovl + OVL_INTSTA) & OVL_FRAME_DONE))
		return IRQ_NONE;
	writel(0, c->ovl + OVL_INTSTA);

	spin_lock_irqsave(&c->drm.event_lock, flags);
	if (c->waiting)
		writel(c->next, c->ovl + OVL_L0_ADDR);
	spin_unlock_irqrestore(&c->drm.event_lock, flags);

	drm_crtc_handle_vblank(crtc);

	spin_lock_irqsave(&c->drm.event_lock, flags);
	if (c->waiting) {
		c->waiting = false;
		if (c->event)
			drm_crtc_send_vblank_event(crtc, c->event);
		c->event = NULL;
		drm_crtc_vblank_put(crtc);
	}
	spin_unlock_irqrestore(&c->drm.event_lock, flags);
	return IRQ_HANDLED;
}

static void clockdrm_send_event(struct drm_crtc *crtc)
{
	spin_lock_irq(&crtc->dev->event_lock);
	if (crtc->state->event)
		drm_crtc_send_vblank_event(crtc, crtc->state->event);
	crtc->state->event = NULL;
	spin_unlock_irq(&crtc->dev->event_lock);
}

static void clockdrm_enable(struct drm_simple_display_pipe *pipe,
			    struct drm_crtc_state *crtc_state,
			    struct drm_plane_state *plane_state)
{
	struct clockdrm *c = to_clockdrm(pipe->crtc.dev);

	writel(drm_fb_dma_get_gem_addr(plane_state->fb, plane_state, 0), c->ovl + OVL_L0_ADDR);
	/* Most programs leave the alpha at 0, which would be black. */
	writel(c->old_con & ~OVL_USE_ALPHA, c->ovl + OVL_L0_CON);
	drm_crtc_vblank_on(&pipe->crtc);
	clockdrm_send_event(&pipe->crtc);
}

static void clockdrm_disable(struct drm_simple_display_pipe *pipe)
{
	struct clockdrm *c = to_clockdrm(pipe->crtc.dev);

	drm_crtc_vblank_off(&pipe->crtc);
	writel(c->old_addr, c->ovl + OVL_L0_ADDR);
	writel(c->old_con, c->ovl + OVL_L0_CON);
	msleep(40);	/* until the last picture's memory is no longer read */
	clockdrm_send_event(&pipe->crtc);
}

static void clockdrm_update(struct drm_simple_display_pipe *pipe,
			    struct drm_plane_state *old)
{
	struct clockdrm *c = to_clockdrm(pipe->crtc.dev);
	struct drm_crtc *crtc = &pipe->crtc;
	struct drm_plane_state *state = pipe->plane.state;

	/* On a start or a stop, enable and disable do it all. */
	if (!state->fb || !crtc->state->active || drm_atomic_crtc_needs_modeset(crtc->state))
		return;
	if (WARN_ON(drm_crtc_vblank_get(crtc)))
		return;
	spin_lock_irq(&c->drm.event_lock);
	if (WARN_ON(c->waiting)) {	/* the helpers wait for the last one first */
		if (c->event)
			drm_crtc_send_vblank_event(crtc, c->event);
		drm_crtc_vblank_put(crtc);
	}
	c->next = drm_fb_dma_get_gem_addr(state->fb, state, 0);
	c->event = crtc->state->event;
	crtc->state->event = NULL;
	c->waiting = true;
	spin_unlock_irq(&c->drm.event_lock);
}

static int clockdrm_check(struct drm_simple_display_pipe *pipe,
			  struct drm_plane_state *plane_state,
			  struct drm_crtc_state *crtc_state)
{
	/* The chip goes on using the bootloader's line length. */
	return plane_state->fb->pitches[0] == WIDTH * 4 ? 0 : -EINVAL;
}

static int clockdrm_enable_vblank(struct drm_simple_display_pipe *pipe)
{
	struct clockdrm *c = to_clockdrm(pipe->crtc.dev);

	writel(0, c->ovl + OVL_INTSTA);
	writel(OVL_FRAME_DONE, c->ovl + OVL_INTEN);
	return 0;
}

static void clockdrm_disable_vblank(struct drm_simple_display_pipe *pipe)
{
	writel(0, to_clockdrm(pipe->crtc.dev)->ovl + OVL_INTEN);
}

static const struct drm_simple_display_pipe_funcs clockdrm_pipe_funcs = {
	.enable = clockdrm_enable,
	.disable = clockdrm_disable,
	.update = clockdrm_update,
	.check = clockdrm_check,
	.enable_vblank = clockdrm_enable_vblank,
	.disable_vblank = clockdrm_disable_vblank,
};

static int clockdrm_get_modes(struct drm_connector *connector)
{
	return drm_connector_helper_get_modes_fixed(connector, &clockdrm_mode);
}

static const struct drm_connector_helper_funcs clockdrm_connector_helper_funcs = {
	.get_modes = clockdrm_get_modes,
};

static const struct drm_connector_funcs clockdrm_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static const struct drm_mode_config_funcs clockdrm_mode_config_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static int clockdrm_open(struct drm_device *drm, struct drm_file *file)
{
	atomic_inc(&to_clockdrm(drm)->users);
	return 0;
}

/*
 * A program may leave its last picture on the screen when it ends. With the last
 * program gone, go back to /dev/fb0. That also frees the memory, and with it the
 * GPU's driver, so that both can be removed.
 */
static void clockdrm_postclose(struct drm_device *drm, struct drm_file *file)
{
	if (atomic_dec_and_test(&to_clockdrm(drm)->users))
		drm_atomic_helper_shutdown(drm);
}

DEFINE_DRM_GEM_DMA_FOPS(clockdrm_fops);

static const struct drm_driver clockdrm_driver = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.name = "clockdrm",
	.desc = "Xiaomi Mi Smart Clock display",
	.major = 1,
	.minor = 0,
	.fops = &clockdrm_fops,
	.open = clockdrm_open,
	.postclose = clockdrm_postclose,
	DRM_GEM_DMA_DRIVER_OPS,
};

static const u32 clockdrm_formats[] = { DRM_FORMAT_XRGB8888 };

static int clockdrm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clockdrm *c;
	struct drm_device *drm;
	struct resource *res;
	int ret, irq;

	c = devm_drm_dev_alloc(dev, &clockdrm_driver, struct clockdrm, drm);
	if (IS_ERR(c))
		return PTR_ERR(c);
	drm = &c->drm;
	platform_set_drvdata(pdev, c);

	/* Not claimed: the desktop's keyboard uses another layer of the same chip. */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -EINVAL;
	c->ovl = devm_ioremap(dev, res->start, resource_size(res));
	if (!c->ovl)
		return -ENOMEM;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	c->old_addr = readl(c->ovl + OVL_L0_ADDR);
	c->old_con = readl(c->ovl + OVL_L0_CON);
	c->old_inten = readl(c->ovl + OVL_INTEN);
	drm_info(drm, "picture at %08x, layer %08x, interrupts %08x\n",
		 c->old_addr, c->old_con, c->old_inten);

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	/* Pictures may be bigger than the screen; the check above has the last word. */
	drm->mode_config.max_width = 2048;
	drm->mode_config.max_height = 2048;
	drm->mode_config.funcs = &clockdrm_mode_config_funcs;

	drm_connector_helper_add(&c->connector, &clockdrm_connector_helper_funcs);
	ret = drm_connector_init(drm, &c->connector, &clockdrm_connector_funcs,
				 DRM_MODE_CONNECTOR_DSI);
	if (ret)
		return ret;
	drm_connector_set_panel_orientation(&c->connector, DRM_MODE_PANEL_ORIENTATION_RIGHT_UP);
	ret = drm_simple_display_pipe_init(drm, &c->pipe, &clockdrm_pipe_funcs, clockdrm_formats,
					   ARRAY_SIZE(clockdrm_formats), NULL, &c->connector);
	if (ret)
		return ret;
	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;

	writel(0, c->ovl + OVL_INTEN);
	writel(0, c->ovl + OVL_INTSTA);
	ret = devm_request_irq(dev, irq, clockdrm_irq, 0, "clockdrm", c);
	if (ret)
		return ret;

	drm_mode_config_reset(drm);
	return drm_dev_register(drm, 0);
}

static void clockdrm_remove(struct platform_device *pdev)
{
	struct clockdrm *c = platform_get_drvdata(pdev);

	drm_dev_unplug(&c->drm);
	drm_atomic_helper_shutdown(&c->drm);
	writel(0, c->ovl + OVL_INTEN);
}

static void clockdrm_shutdown(struct platform_device *pdev)
{
	struct clockdrm *c = platform_get_drvdata(pdev);

	drm_atomic_helper_shutdown(&c->drm);
}

static const struct of_device_id clockdrm_match[] = {
	{ .compatible = "xiaomi,x04g-display" },
	{ }
};
MODULE_DEVICE_TABLE(of, clockdrm_match);

static struct platform_driver clockdrm_platform_driver = {
	.probe = clockdrm_probe,
	.remove = clockdrm_remove,
	.shutdown = clockdrm_shutdown,
	.driver = {
		.name = "clockdrm",
		.of_match_table = clockdrm_match,
	},
};
module_platform_driver(clockdrm_platform_driver);

MODULE_DESCRIPTION("Mi Smart Clock display, as the bootloader leaves it");
MODULE_LICENSE("GPL");
