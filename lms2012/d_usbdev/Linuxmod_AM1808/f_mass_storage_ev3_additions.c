/*
 * EV3 1.10E additions/modifications to upstream Linux 2.6.33-rc4
 * drivers/usb/gadget/f_mass_storage.c (FSG_DRIVER_VERSION "2009/09/11").
 *
 * Reconstructed directly from LME-EV3_Firmware_1.10E.bin (sys/mod/d_usbdev.ko,
 * which retains its full .symtab).
 *
 * To build d_usbdev.ko:
 *   1. Copy drivers/usb/gadget/f_mass_storage.c (and storage_common.c) from
 *      the EV3 Linux 2.6.33-rc4 kernel tree into this directory.
 *   2. Apply the 6 small changes documented below to f_mass_storage.c.
 *   3. Compile with `make` (note: LEGO built 1.10E d_usbdev.ko with DEBUG enabled).
 */

/* -------------------------------------------------------------------------
 * 1. Module parameters (declared via standard Linux 2.6.33 macro):
 *    Provides: file, ro, removable, cdrom, luns, stall (default stall=1)
 * ------------------------------------------------------------------------- */
static struct fsg_module_parameters fsg_mod_data = {
    .stall = 1,
};
FSG_MODULE_PARAMETERS(/* no prefix */, fsg_mod_data);

/* -------------------------------------------------------------------------
 * 2. Global pointer to the active fsg_dev instance, saved in fsg_add():
 *    Inside fsg_add(), right after `fsg = kzalloc(sizeof *fsg, GFP_KERNEL);`:
 *      _fsg = fsg;
 * ------------------------------------------------------------------------- */
static struct fsg_dev *_fsg;

/* -------------------------------------------------------------------------
 * 3. Sysfs attribute `/sys/devices/platform/musb_hdrc/gadget/lun0/active`
 *    Used by uf2d to deactivate/reactivate (force USB re-enumeration) when
 *    virtual FAT16 contents change.
 * ------------------------------------------------------------------------- */
static int isActive(void)
{
    return _fsg->function.config->cdev->deactivations == 0;
}

static ssize_t fsg_show_active(struct device *dev,
                               struct device_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", isActive());
}

static ssize_t fsg_store_active(struct device *dev,
                                struct device_attribute *attr,
                                const char *buf, size_t count)
{
    int val;

    if (sscanf(buf, "%d", &val) != 1)
        return -EINVAL;

    if (val != isActive()) {
        if (val == 0) {
            usb_function_deactivate(&_fsg->function);
        } else if (val == 1) {
            usb_function_activate(&_fsg->function);
        } else {
            return -EINVAL;
        }
    }
    return count;
}

static DEVICE_ATTR(active, 0644, fsg_show_active, fsg_store_active);

/*
 * Inside fsg_common_init(), right after:
 *   rc = device_create_file(&curlun->dev, &dev_attr_ro);
 *   if (rc) goto error_luns;
 *   rc = device_create_file(&curlun->dev, &dev_attr_file);
 *   if (rc) goto error_luns;
 * Add:
 *   rc = device_create_file(&curlun->dev, &dev_attr_active);
 *   if (rc) goto error_luns;
 */

/* -------------------------------------------------------------------------
 * 4. Notify uf2d (NBD server on /dev/nbd0) on USB disconnect/config change.
 *    Called inside handle_exception() in `case FSG_STATE_CONFIG_CHANGE:`
 *    immediately before `rc = do_set_config(common, new_config);`.
 *
 *    Writes a 512-byte magic sector at offset 50000 * 512 (0x0186a000) twice
 *    with O_SYNC enabled so the kernel flushes the request through /dev/nbd0
 *    to uf2d.
 * ------------------------------------------------------------------------- */
#define UF2D_SHUTDOWN_OFFSET  (50000LL * 512LL) /* 0x0186a000 */
#define UF2D_SHUTDOWN_MAGIC0  0x20da6d81U
#define UF2D_SHUTDOWN_MAGIC1  0x747e09d4U

static void shutdown_server(void)
{
    struct file *filp = fsg_common->luns[0].filp;

    printk("shutdown_server filp=%p\n", filp);
    if (filp) {
        u32 buf[512 / sizeof(u32)];
        loff_t pos = UF2D_SHUTDOWN_OFFSET;

        memset(buf, 0, sizeof(buf));
        buf[0] = UF2D_SHUTDOWN_MAGIC0;
        buf[1] = UF2D_SHUTDOWN_MAGIC1;

        filp->f_flags |= O_SYNC; /* 0x101000 on ARM Linux 2.6.33 */
        vfs_write(filp, (const char __user *)buf, sizeof(buf), &pos);
        vfs_write(filp, (const char __user *)buf, sizeof(buf), &pos);
    }
}

/* -------------------------------------------------------------------------
 * 5. Inside fsg_disable(), before raise_exception(..., FSG_STATE_CONFIG_CHANGE):
 *      printk("fsg_disable filp=%p\n", fsg->common->luns[0].filp);
 *
 * 6. Inside do_read() and do_write(), right after LBA range validation:
 *      printk("Uread off=%d cnt=%d\n", lba, common->data_size_from_cmnd);
 *      printk("Uwrite off=%d cnt=%d\n", lba, common->data_size_from_cmnd);
 * ------------------------------------------------------------------------- */
