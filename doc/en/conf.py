# Sphinx configuration - English documentation of gAgent.
# The French documentation (doc/) is the reference; doc/en/ mirrors it
# file by file, with the same paths.

import os
import shutil
import subprocess

project   = 'gAgent'
copyright = '2025-2026, Halim Djerroud - LISV, UVSQ, Université Paris-Saclay'
author    = 'Halim Djerroud'
release   = '2.0.1'
version   = '2.0'

extensions = [
    'sphinx.ext.autodoc',
    'sphinx.ext.viewcode',
    'sphinx.ext.githubpages',
    'sphinx.ext.todo',
    'sphinx.ext.graphviz',
]

# The API reference comes from Doxygen through Breathe, shared with the
# French documentation (doc/_doxygen/xml).
try:
    import breathe  # noqa: F401
    extensions.append('breathe')
except ImportError:
    print('warning: breathe is not installed, the API reference will be empty')

_here = os.path.dirname(os.path.abspath(__file__))
breathe_projects = {'gAgent': os.path.join(_here, '..', '_doxygen', 'xml')}
breathe_default_project = 'gAgent'
breathe_default_members = ('members', 'undoc-members')

templates_path   = ['_templates']
exclude_patterns = ['_build', 'Thumbs.db', '.DS_Store']
language         = 'en'
todo_include_todos = True

try:
    import sphinx_rtd_theme  # noqa: F401
    html_theme = 'sphinx_rtd_theme'
except ImportError:
    html_theme = 'alabaster'
html_static_path = []
html_logo = '../_static/gagent-logo.png'
html_theme_options = {
    'navigation_depth': 4,
    'collapse_navigation': False,
    'sticky_navigation': True,
    'includehidden': True,
    'titles_only': False,
} if html_theme == 'sphinx_rtd_theme' else {}


def run_doxygen(app):
    root = os.path.join(_here, '..', '..')
    doxy_file = os.path.join(root, 'Doxyfile.sphinx')
    if os.path.exists(doxy_file) and shutil.which('doxygen'):
        subprocess.run(['doxygen', doxy_file], cwd=root, check=True)


def setup(app):
    app.connect('builder-inited', run_doxygen)
