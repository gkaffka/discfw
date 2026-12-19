use std::io::{BufRead, Write};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Instant;

use clap::{Args, Parser, Subcommand};
use discfw_flasher_core::image::{self, Flavor, Image};
use discfw_flasher_core::maskrom::session::{self, Job};
use discfw_flasher_core::platform::udev;
use discfw_flasher_core::serial::update;
use discfw_flasher_core::release::{self, Channel};
use discfw_flasher_core::{AFTER_FULL_WRITE, Error, Event, Reporter, stock};

#[derive(Parser)]
#[command(name = "discfw-flasher", version = crate::VERSION, about = "Install, update or remove discfw on the FiiO Snowsky Disc. Without arguments: the graphical flasher.")]
pub struct Cli {
    #[command(subcommand)]
    pub cmd: Option<Cmd>,
}

#[derive(Args)]
pub struct Source {
    /// discfw image (*.squashfs); omit with --latest or --nightly
    image: Option<PathBuf>,
    /// download the newest stable discfw image from GitHub
    #[arg(long, conflicts_with_all = ["image", "nightly"])]
    latest: bool,
    /// download the newest nightly discfw image from GitHub
    #[arg(long, conflicts_with = "image")]
    nightly: bool,
}

#[derive(Subcommand)]
pub enum Cmd {
    /// Full write over USB in mask-ROM mode (power off, hold Volume Down, plug USB)
    Install {
        #[command(flatten)]
        src: Source,
        /// rewrite blocks even when they already hold the same data
        #[arg(long)]
        no_skip: bool,
        /// do not ask for confirmation
        #[arg(long, short)]
        yes: bool,
    },
    /// Full write of FiiO's stock rootfs that goes with the Disc's kernel (downloads FiiO's update unless --zip is given)
    RestoreStock {
        /// FiiO's update for the Disc's kernel, e.g. SNOWSKY_DISC_update_20261216_v273.zip
        #[arg(long)]
        zip: Option<PathBuf>,
        #[arg(long, short)]
        yes: bool,
    },
    /// Update a player that runs discfw, over its USB serial console (no mask-ROM needed)
    Update {
        #[command(flatten)]
        src: Source,
        /// serial port (default: the one discfw player found)
        #[arg(long)]
        port: Option<String>,
        #[arg(long, short)]
        yes: bool,
    },
    /// Mask-ROM, read only: NAND, bad blocks, stock base, timings
    Probe {
        /// also save the raw status words here
        #[arg(long)]
        dump: Option<PathBuf>,
    },
    /// Mask-ROM, read only: print the status a writer left in the Disc's RAM (after a failed run)
    #[command(hide = true)]
    Attach {
        #[arg(long)]
        dump: Option<PathBuf>,
    },
    /// Check an image file (no device needed)
    Check {
        #[command(flatten)]
        src: Source,
    },
    /// Open the window with an image already chosen
    #[cfg(feature = "gui")]
    Gui { image: Option<PathBuf> },
    /// Linux: show or install the udev rule for USB access without root
    Udev {
        #[arg(long)]
        install: bool,
    },
    #[cfg(windows)]
    #[command(hide = true)]
    BindWinusb,
}

fn reporter() -> Reporter {
    let last = Arc::new(Mutex::new((Instant::now(), 0u64)));
    Reporter::new(move |e| {
        let mut err = std::io::stderr().lock();
        match e {
            Event::Stage(s) => {
                let _ = writeln!(err, "\r\x1b[K==> {s}");
            }
            Event::Log(s) => {
                let _ = writeln!(err, "\r\x1b[K    {s}");
            }
            Event::Progress { done, total } => {
                let mut l = last.lock().unwrap();
                let pct = (done * 100).checked_div(total).unwrap_or(0);
                if pct != l.1 || l.0.elapsed().as_millis() > 500 || done == total {
                    *l = (Instant::now(), pct);
                    let _ = write!(err, "\r\x1b[K    {pct:3}%  {done}/{total}");
                    if done == total {
                        let _ = writeln!(err);
                    }
                    let _ = err.flush();
                }
            }
        }
    })
}

fn confirm(what: &str, yes: bool) -> Result<(), Error> {
    eprintln!("{what}");
    if yes {
        return Ok(());
    }
    eprint!("Type 'flash' to continue: ");
    let _ = std::io::stderr().flush();
    let mut line = String::new();
    std::io::stdin().lock().read_line(&mut line)?;
    if line.trim() == "flash" { Ok(()) } else { Err(Error::Cancelled) }
}

fn resolve(src: Source, rep: &Reporter) -> Result<Image, Error> {
    let channel = if src.latest {
        Some(Channel::Stable)
    } else {
        src.nightly.then_some(Channel::Nightly)
    };
    let path = match (src.image, channel) {
        (Some(p), _) => p,
        (None, Some(ch)) => {
            rep.stage(format!("Looking up the newest {} discfw image", ch.name()));
            let r = release::latest(ch)?;
            rep.log(format!("{}: {}", r.name, r.asset));
            release::download(&r, rep)?
        }
        (None, None) => return Err(Error::Image("give an image file, --latest or --nightly".into())),
    };
    image::open(&path)
}

fn full_write(job: Job, yes: bool, rep: &Reporter) -> Result<(), Error> {
    match &job {
        Job::Write { image: img, .. } => eprintln!("image: {} ({})\nsha256: {}", img.path.display(), img.describe(), img.sha256),
        _ => eprintln!("image: FiiO's stock rootfs for the kernel the Disc has ({}), downloaded from FiiO if not cached", stock::names()),
    }
    confirm(
        &format!(
            "Writes only the rootfs partition, after the Disc proves its kernel and recovery are FiiO's ({}). Takes about a minute; do not unplug.",
            stock::names()
        ),
        yes,
    )?;
    let out = session::run(job, rep)?;
    eprintln!("{}\n{AFTER_FULL_WRITE}", out.summary);
    Ok(())
}

pub fn run(cmd: Cmd) -> Result<(), Error> {
    let rep = reporter();
    match cmd {
        Cmd::Check { src } => {
            let img = resolve(src, &rep)?;
            println!("{}: {}\nsha256 {}", img.path.display(), img.describe(), img.sha256);
            if let Flavor::Discfw { .. } = img.flavor {
                println!("update over USB serial: {}", if img.has_discflash { "yes" } else { "no (no /usr/sbin/discflash)" });
            }
            Ok(())
        }
        Cmd::Install { src, no_skip, yes } => {
            let img = resolve(src, &rep)?;
            if let Flavor::Stock(v) = img.flavor {
                eprintln!("this is FiiO's stock {} rootfs", v.name);
            }
            full_write(Job::Write { image: &img, skip_same: !no_skip }, yes, &rep)
        }
        Cmd::RestoreStock { zip: Some(zip), yes } => {
            let img = image::open(&stock::image_from_zip(&zip, &rep)?)?;
            full_write(Job::Write { image: &img, skip_same: true }, yes, &rep)
        }
        Cmd::RestoreStock { zip: None, yes } => full_write(Job::RestoreStock, yes, &rep),
        Cmd::Update { src, port, yes } => {
            let img = resolve(src, &rep)?;
            eprintln!("image: {} ({})", img.path.display(), img.describe());
            confirm("Copies the image to the player, restarts it into the image once, then writes the NAND blocks that differ.", yes)?;
            let summary = update::update(&img, port.as_deref(), &rep)?;
            eprintln!("{summary}\nThe player now runs the new image; it boots it from the NAND from now on.");
            Ok(())
        }
        Cmd::Probe { dump } => {
            let out = session::run(Job::Probe, &rep)?;
            println!("{}", out.summary);
            if let Some(p) = dump {
                let text: String = out.status.iter().enumerate().map(|(i, w)| format!("{i} {w:#010x}\n")).collect();
                std::fs::write(&p, text)?;
                eprintln!("status words saved to {}", p.display());
            }
            eprintln!("Nothing was written. {AFTER_FULL_WRITE}");
            Ok(())
        }
        Cmd::Attach { dump } => {
            let s = session::attach(&rep)?;
            println!("{}", session::status_lines(&s));
            if let Some(p) = dump {
                let text: String = s.iter().enumerate().map(|(i, w)| format!("{i} {w:#010x}\n")).collect();
                std::fs::write(&p, text)?;
            }
            Ok(())
        }
        Cmd::Udev { install } => udev_cmd(install),
        #[cfg(feature = "gui")]
        Cmd::Gui { image } => {
            crate::gui::run(image);
            Ok(())
        }
        #[cfg(windows)]
        Cmd::BindWinusb => discfw_flasher_core::platform::winusb::bind().map(|msg| println!("{msg}")),
    }
}

fn udev_cmd(install: bool) -> Result<(), Error> {
    if !cfg!(target_os = "linux") {
        println!("udev rules are only needed on Linux");
        return Ok(());
    }
    if !install {
        println!("{}", udev::RULE);
        println!("state: {:?}\ninstall with:\n{}", udev::state(), udev::install_command());
        return Ok(());
    }
    if udev::is_root() {
        udev::install_as_root()?;
    } else if udev::has_pkexec() {
        udev::install_with_pkexec()?;
    } else {
        return Err(Error::Io(std::io::Error::other(format!("run as root, or:\n{}", udev::install_command()))));
    }
    println!("installed {}", Path::new(udev::RULE_PATH).display());
    Ok(())
}
