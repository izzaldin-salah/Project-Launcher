import { useEffect, useMemo, useState } from 'react'

type IconName =
  | 'app'
  | 'folder'
  | 'pin'
  | 'clock'
  | 'settings'
  | 'search'
  | 'plus'
  | 'grid'
  | 'list'
  | 'more'
  | 'copy'
  | 'arrow'
  | 'refresh'
  | 'close'
  | 'check'

function Icon({ name, size = 18 }: { name: IconName; size?: number }) {
  const paths: Record<IconName, React.ReactNode> = {
    app: <><rect x="3" y="3" width="7" height="7" rx="2" /><rect x="14" y="3" width="7" height="7" rx="2" /><rect x="3" y="14" width="7" height="7" rx="2" /><rect x="14" y="14" width="7" height="7" rx="2" /></>,
    folder: <path d="M3 6.5A2.5 2.5 0 0 1 5.5 4H9l2 2h7.5A2.5 2.5 0 0 1 21 8.5v8A2.5 2.5 0 0 1 18.5 19h-13A2.5 2.5 0 0 1 3 16.5z" />,
    pin: <path d="m14 4 6 6-3.5 1.5-3 3L12 20l-2-2 1-5-3-3-4 1 7-7z" />,
    clock: <><circle cx="12" cy="12" r="9" /><path d="M12 7v5l3.5 2" /></>,
    settings: <><circle cx="12" cy="12" r="3" /><path d="M19.4 15a1.7 1.7 0 0 0 .3 1.9l.1.1-2.8 2.8-.1-.1a1.7 1.7 0 0 0-1.9-.3 1.7 1.7 0 0 0-1 1.6v.2h-4V21a1.7 1.7 0 0 0-1-1.6 1.7 1.7 0 0 0-1.9.3l-.1.1L4.2 17l.1-.1a1.7 1.7 0 0 0 .3-1.9A1.7 1.7 0 0 0 3 14H2.8v-4H3a1.7 1.7 0 0 0 1.6-1 1.7 1.7 0 0 0-.3-1.9L4.2 7 7 4.2l.1.1a1.7 1.7 0 0 0 1.9.3 1.7 1.7 0 0 0 1-1.6v-.2h4V3a1.7 1.7 0 0 0 1 1.6 1.7 1.7 0 0 0 1.9-.3l.1-.1L19.8 7l-.1.1a1.7 1.7 0 0 0-.3 1.9 1.7 1.7 0 0 0 1.6 1h.2v4H21a1.7 1.7 0 0 0-1.6 1Z" /></>,
    search: <><circle cx="11" cy="11" r="7" /><path d="m20 20-4-4" /></>,
    plus: <path d="M12 5v14M5 12h14" />,
    grid: <><rect x="4" y="4" width="6" height="6" rx="1" /><rect x="14" y="4" width="6" height="6" rx="1" /><rect x="4" y="14" width="6" height="6" rx="1" /><rect x="14" y="14" width="6" height="6" rx="1" /></>,
    list: <><path d="M9 6h11M9 12h11M9 18h11" /><circle cx="4" cy="6" r=".5" fill="currentColor" /><circle cx="4" cy="12" r=".5" fill="currentColor" /><circle cx="4" cy="18" r=".5" fill="currentColor" /></>,
    more: <><circle cx="5" cy="12" r="1" fill="currentColor" /><circle cx="12" cy="12" r="1" fill="currentColor" /><circle cx="19" cy="12" r="1" fill="currentColor" /></>,
    copy: <><rect x="8" y="8" width="11" height="11" rx="2" /><path d="M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2" /></>,
    arrow: <><path d="M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6M15 3h6v6M10 14L21 3" /></>,
    refresh: <><path d="M20 7v5h-5" /><path d="M18.2 16a8 8 0 1 1 .6-7L20 12" /></>,
    close: <path d="m6 6 12 12M18 6 6 18" />,
    check: <path d="m5 12 4 4L19 6" />,
  }
  return <svg width={size} height={size} viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">{paths[name]}</svg>
}

type Project = {
  id: number
  name: string
  folder: string
  path: string
  type: string
  color: string
  initial: string
  pinned: boolean
  updated: string
  tags: string[]
}

const initialProjects: Project[] = [
  { id: 1, name: 'Aperture', folder: 'aperture-web', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\aperture-web', type: 'React', color: '#7c6cf2', initial: 'A', pinned: true, updated: '12 min ago', tags: ['TS'] },
  { id: 2, name: 'Northwind', folder: 'northwind-dashboard', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\northwind-dashboard', type: 'Next.js', color: '#1ba78a', initial: 'N', pinned: true, updated: 'Yesterday', tags: ['JS'] },
  { id: 3, name: 'Relay API', folder: 'relay-services', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\relay-services', type: 'Node.js', color: '#e68b42', initial: 'R', pinned: true, updated: '2 days ago', tags: ['JS'] },
  { id: 4, name: 'Canvas', folder: 'canvas-editor', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\canvas-editor', type: 'Vue', color: '#3f9f79', initial: 'C', pinned: false, updated: '3 days ago', tags: ['V'] },
  { id: 5, name: 'Orbit', folder: 'orbit-mobile', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\orbit-mobile', type: 'React Native', color: '#3f8bd8', initial: 'O', pinned: false, updated: '5 days ago', tags: ['TS'] },
  { id: 6, name: 'Meridian', folder: 'meridian-docs', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\meridian-docs', type: 'Astro', color: '#d5678b', initial: 'M', pinned: false, updated: '1 week ago', tags: ['MD'] },
  { id: 7, name: 'Pocket UI', folder: 'pocket-components', path: 'C:\\Users\\Alex\\Documents\\PROJECTS\\pocket-components', type: 'Storybook', color: '#9b65ce', initial: 'P', pinned: false, updated: '2 weeks ago', tags: ['TS'] },
]

function ProjectMark({ project, small = false }: { project: Project; small?: boolean }) {
  return (
    <div className={`project-mark ${small ? 'small' : ''}`} style={{ background: project.color }}>
      <span>{project.initial}</span>
      <i>{project.tags[0]}</i>
    </div>
  )
}

function App() {
  const [projects, setProjects] = useState(initialProjects)
  const [query, setQuery] = useState('')
  const [view, setView] = useState<'grid' | 'list'>(() => (localStorage.getItem('launcher-view') as 'grid' | 'list') || 'grid')
  const [section, setSection] = useState<'all' | 'pinned' | 'recent'>('all')
  const [settingsOpen, setSettingsOpen] = useState(false)
  const [ide, setIde] = useState(() => localStorage.getItem('launcher-ide') || 'Visual Studio Code')
  const [copied, setCopied] = useState<number | null>(null)
  const [launched, setLaunched] = useState<number | null>(null)
  const [refreshing, setRefreshing] = useState(false)

  useEffect(() => localStorage.setItem('launcher-view', view), [view])
  useEffect(() => localStorage.setItem('launcher-ide', ide), [ide])
  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape' && settingsOpen) {
        setSettingsOpen(false)
      }
      if ((event.ctrlKey || event.metaKey) && event.key === ',') {
        event.preventDefault()
        setSettingsOpen((open) => !open)
      }
    }
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [settingsOpen])

  const visibleProjects = useMemo(() => {
    const normalized = query.trim().toLowerCase()
    return projects.filter((project) => {
      const matchesSearch = !normalized || `${project.name} ${project.folder} ${project.type}`.toLowerCase().includes(normalized)
      return matchesSearch && (section !== 'pinned' || project.pinned)
    })
  }, [projects, query, section])

  const pinned = visibleProjects.filter((project) => project.pinned)
  const others = visibleProjects.filter((project) => !project.pinned)

  const togglePin = (id: number) => setProjects((items) => items.map((project) => project.id === id ? { ...project, pinned: !project.pinned } : project))
  const copyPath = async (project: Project) => {
    try { await navigator.clipboard.writeText(project.path) } catch { /* Clipboard may be unavailable in preview. */ }
    setCopied(project.id)
    window.setTimeout(() => setCopied(null), 1400)
  }
  const launch = (id: number) => {
    setLaunched(id)
    window.setTimeout(() => setLaunched(null), 1800)
  }
  const refresh = () => {
    setRefreshing(true)
    window.setTimeout(() => setRefreshing(false), 850)
  }

  const renderCard = (project: Project) => (
    <article className={`project-card ${view === 'list' ? 'list-card' : ''}`} key={project.id}>
      <button type="button" className={`pin-button ${project.pinned ? 'active' : ''}`} onClick={() => togglePin(project.id)} aria-label={project.pinned ? `Unpin ${project.name}` : `Pin ${project.name}`} aria-pressed={project.pinned} title={project.pinned ? 'Unpin from Working now' : 'Pin to Working now'}>
        <Icon name="pin" size={15} />
      </button>
      <ProjectMark project={project} small={view === 'list'} />
      <div className="project-copy">
        <h3>{project.name}</h3>
        {project.name !== project.folder && <p>{project.folder}</p>}
        <div className="project-meta"><span className="stack-chip">{project.type}</span><span>{project.updated}</span></div>
      </div>
      <div className="project-actions">
        <button type="button" onClick={() => copyPath(project)} aria-label={`Copy path for ${project.name}`} title="Copy folder path">
          <Icon name={copied === project.id ? 'check' : 'copy'} size={16} />
        </button>
        <button type="button" className="open-project" onClick={() => launch(project.id)} aria-label={`Open ${project.name}`} title={`Open in ${ide}`}>
          <span>{launched === project.id ? 'Opening…' : 'Open'}</span> <Icon name="arrow" size={14} />
        </button>
        <button type="button" aria-label={`More options for ${project.name}`} title="Project options"><Icon name="more" size={17} /></button>
      </div>
    </article>
  )

  return (
    <div className="app-shell">
      <aside className="sidebar">
        <div className="brand">
          <div className="brand-mark"><Icon name="app" size={19} /></div>
          <div><strong>Project Launcher</strong><span>Local workspace</span></div>
        </div>

        <nav aria-label="Primary navigation">
          <p className="nav-label">Workspace</p>
          <button type="button" className={section === 'all' ? 'active' : ''} aria-current={section === 'all' ? 'page' : undefined} onClick={() => setSection('all')}><Icon name="folder" /><span>All projects</span><em>{projects.length}</em></button>
          <button type="button" className={section === 'pinned' ? 'active' : ''} aria-current={section === 'pinned' ? 'page' : undefined} onClick={() => setSection('pinned')}><Icon name="pin" /><span>Working now</span><em>{projects.filter((p) => p.pinned).length}</em></button>
          <button type="button" className={section === 'recent' ? 'active' : ''} aria-current={section === 'recent' ? 'page' : undefined} onClick={() => setSection('recent')}><Icon name="clock" /><span>Recently opened</span></button>
        </nav>

        <div className="source-block">
          <p className="nav-label">Projects directory</p>
          <button type="button" className="source" aria-label="Change projects directory: Documents\PROJECTS">
            <span className="folder-box"><Icon name="folder" size={16} /></span>
            <span><strong>PROJECTS</strong><small>Documents</small></span>
            <Icon name="more" size={16} />
          </button>
        </div>

        <div className="sidebar-bottom">
          <button type="button" onClick={() => setSettingsOpen(true)}><Icon name="settings" /><span>Settings</span><kbd>Ctrl ,</kbd></button>
          <div className="profile">
            <span className="avatar" aria-hidden="true">AD</span>
            <span><strong>Alex Doe</strong><small>{projects.length} local projects</small></span>
            <span className="status-dot" aria-hidden="true" />
          </div>
        </div>
      </aside>

      <main>
        <header>
          <div>
            <h1>{section === 'pinned' ? 'Working now' : section === 'recent' ? 'Recently opened' : 'Good morning, Alex.'}</h1>
            <p>{section === 'all' ? 'Pick up where you left off or start something new.' : 'Your projects, ready when you are.'}</p>
          </div>
          <button type="button" className="add-project" aria-label="Add project"><Icon name="plus" size={17} /><span>Add project</span></button>
        </header>

        <div className="toolbar">
          <label className="search">
            <Icon name="search" size={18} />
            <input value={query} onChange={(event) => setQuery(event.target.value)} placeholder="Search projects by name or folder…" aria-label="Search projects by name or folder" />
            {query && (
              <button type="button" className="clear-search" onClick={() => setQuery('')} aria-label="Clear search query" title="Clear search">
                <Icon name="close" size={14} />
              </button>
            )}
            <kbd>Ctrl K</kbd>
          </label>
          <button type="button" className={`refresh ${refreshing ? 'spinning' : ''}`} onClick={refresh} aria-label="Refresh projects" title="Refresh projects"><Icon name="refresh" size={17} /></button>
          <div className="view-toggle" role="group" aria-label="Layout view">
            <button type="button" className={view === 'grid' ? 'active' : ''} onClick={() => setView('grid')} aria-label="Grid view" aria-pressed={view === 'grid'}><Icon name="grid" size={17} /></button>
            <button type="button" className={view === 'list' ? 'active' : ''} onClick={() => setView('list')} aria-label="List view" aria-pressed={view === 'list'}><Icon name="list" size={18} /></button>
          </div>
        </div>

        {visibleProjects.length ? (
          <>
            {pinned.length > 0 && (
              <section className="project-section">
                <div className="section-heading"><div><span className="live-dot" aria-hidden="true" /><h2>Working now</h2><span className="section-count">{pinned.length}</span></div><p>Pinned for quick access</p></div>
                <div className={`project-grid ${view}`}>{pinned.map(renderCard)}</div>
              </section>
            )}
            {others.length > 0 && (
              <section className="project-section all-section">
                <div className="section-heading"><div><h2>{section === 'recent' ? 'Recent projects' : 'All projects'}</h2><span className="section-count">{others.length}</span></div><p>Updated automatically from your projects directory</p></div>
                <div className={`project-grid ${view}`}>{others.map(renderCard)}</div>
              </section>
            )}
          </>
        ) : (
          <div className="empty-state">
            <div><Icon name="search" size={25} /></div>
            <h2>No projects found</h2>
            <p>Try another search or add a project directory.</p>
            <button type="button" onClick={() => setQuery('')}>Clear search</button>
          </div>
        )}

        <footer><span><i aria-hidden="true" /> Watching C:\Users\Alex\Documents\PROJECTS</span><span>Last checked just now</span></footer>
      </main>

      {settingsOpen && (
        <div className="modal-backdrop" onMouseDown={(event) => event.target === event.currentTarget && setSettingsOpen(false)}>
          <section className="settings-panel" role="dialog" aria-modal="true" aria-labelledby="settings-title">
            <div className="modal-head"><div><h2 id="settings-title">Settings</h2><p className="modal-subtitle">Your editor, workspace, and Windows preferences.</p></div><button type="button" onClick={() => setSettingsOpen(false)} aria-label="Close settings"><Icon name="close" /></button></div>
            <div className="setting-row">
              <div><label htmlFor="default-editor-select"><strong>Default editor</strong></label><p>Projects will open using this application.</p></div>
              <select id="default-editor-select" value={ide} onChange={(event) => setIde(event.target.value)}><option>Visual Studio Code</option><option>Antigravity</option><option>Cursor</option><option>System default</option></select>
            </div>
            <div className="setting-row">
              <div><strong>Projects directory</strong><p>The folder scanned for local projects.</p></div>
              <button type="button" className="path-button"><Icon name="folder" size={16} /> Documents\PROJECTS</button>
            </div>
            <ToggleSetting title="Launch at startup" description="Start Project Launcher when you sign in." />
            <ToggleSetting title="Global shortcut" description="Open Launcher anywhere with Ctrl + Shift + P." defaultOn />
            <ToggleSetting title="Minimize to system tray" description="Keep Launcher ready in the background." defaultOn />
            <div className="modal-footer"><span>Preferences save automatically</span><button type="button" onClick={() => setSettingsOpen(false)}>Done</button></div>
          </section>
        </div>
      )}

      {copied !== null && <div className="toast" role="status" aria-live="polite"><Icon name="check" size={16} /> Project path copied</div>}
      {launched !== null && <div className="toast" role="status" aria-live="polite"><span className="toast-loader" /> Opening in {ide}</div>}
    </div>
  )
}

function ToggleSetting({ title, description, defaultOn = false }: { title: string; description: string; defaultOn?: boolean }) {
  const [on, setOn] = useState(defaultOn)
  return <div className="setting-row"><div><strong>{title}</strong><p>{description}</p></div><button type="button" onClick={() => setOn(!on)} className={`switch ${on ? 'on' : ''}`} aria-label={title} aria-pressed={on}><span /></button></div>
}

export default App
